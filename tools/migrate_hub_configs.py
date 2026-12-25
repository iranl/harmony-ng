#!/usr/bin/env python3
"""Harmony Hub v2.0 Configuration Migration Utility.

Migrates:
1. Stock Logitech configurations (/data/resources/DeviceList.json & ActivityList.json)
2. Codex v1.x configurations (/data/codex/)
3. Legacy backup bundles (harmony_backup_bundle.json)

Produces 100% canonical v2.0 schema files:
- /data/harmony/config/devices.json
- /data/harmony/config/activities.json
- /data/harmony/config/settings.json
- /data/harmony/mqtt.json
- /data/harmony/remote_slot<N>_map.json (N = 1 to 6)
- /data/harmony/bt_remote_map.json

A legacy bt-devices.json (Bluetooth device -> host address) is folded into devices.json,
the only device-to-host mapping; it is not written any more.
"""

from __future__ import annotations

import argparse
import base64
import binascii
import json
import os
import pathlib
import re
import shutil
import sys
import tarfile
from typing import Any, Dict, List, Optional, Tuple

# Logitech "Transport" is a bitmask, of a device (every transport it has) and of each command (its
# own, "TransportType"): 1 = IR, 2 = HID over an RF dongle, 8 = classic Bluetooth (PS3, Wii),
# 32 = the Hub as a Bluetooth keyboard (33 = IR + Bluetooth, e.g. a TV with a BT keyboard),
# 64 = network (the stock Lua plugins roku, sonos, heos; 65 = network + IR)
TRANSPORT_IR = 1
TRANSPORT_RF_DONGLE = 2
TRANSPORT_BT_CLASSIC = 8
TRANSPORT_BT = 32
TRANSPORT_IP = 64

# Stock network (64) devices whose commands a Harmony-NG plugin sends, by a word of the device's
# manufacturer or model (lower case): plugin id. The plugin maps the stock command names
# (roku-ecp's map_roku_key passes an unknown name through as the key). Its address is not in the
# stock config (stock found the device by SSDP), so the user sets it in the plugin settings.
STOCK_IP_PLUGINS = {"roku": "roku-ecp"}

# Where the stock commands that the migration leaves out are listed (under the destination folder,
# outside the files the deploy uploads)
DROPPED_COMMANDS_FILE = os.path.join("report", "migration_dropped.json")

# The Hub's RF remote slots (payload/source/remote_slots.h REMOTE_SLOT_MAX)
REMOTE_SLOT_MAX = 6
SLOT_MAP_FILES = tuple(f"remote_slot{n}_map.json" for n in range(1, REMOTE_SLOT_MAX + 1))

# The RF protocol carries this many bytes of a device id: a longer id never matches on the
# Hub's RF side, so the migration gives such devices short ids (shorten_long_device_ids())
RF_DEVICE_ID_MAX = 4

# Delay for migrated input steps when the stock InputFeature has none (ms)
DEFAULT_INPUT_STEP_DELAY_MS = 300

# A device's input list (docs/API.md 3.2, config_sanitize.h DEVICE_INPUTS_MAX and
# DEVICE_INPUT_NAME_MAX): at most 32 entries, names of 1 to 63 bytes of UTF-8 text without
# control characters, unique without case; each names a command of the device
DEVICE_INPUTS_MAX = 32
DEVICE_INPUT_NAME_MAX = 63
# A stock input of several commands keeps its last one only when the commands before it just close
# a menu (compared without case), and no input becomes a navigation key: an input reached by a walk
# through the device's source menu ("Source, DirectionDown, Select") would store Select, which
# selects nothing, and a command in the list fires once instead of repeating while held
STOCK_INPUT_MENU_CLOSERS = frozenset({"exit"})
STOCK_INPUT_NAVIGATION = frozenset({
    "directionup", "directiondown", "directionleft", "directionright", "select", "ok", "enter",
    "back", "return", "exit", "menu",
})
# A stock input of several commands that is a fixed sequence (an Onkyo's "FM" = InputTuner,
# InputFM) becomes a device macro (docs/API.md 3.2, "transport": "macro") that the input names.
# A sequence is fixed when no navigation key comes before a command that selects an input by
# itself (Input<Name>, not a key that opens or steps through a source menu): a walk through a
# source menu from where it opens ("Source, DirectionDown, Select") depends on the input the
# device is on, which a macro cannot know (the menu profiles of roadmap 3.14, #735).
STOCK_INPUT_MENU_KEYS = frozenset({
    "inputselect", "inputnext", "inputprev", "inputprevious", "inputtoggle", "inputcycle", "inputmenu",
})
# A macro holds at most 32 steps (hw_macro.h HW_MACRO_MAX_STEPS); its name is "Input <input>",
# a command name of at most 127 bytes
MACRO_STEPS_MAX = 32
STOCK_INPUT_MACRO_PREFIX = "Input "

# Button names hub_rf's map_button_code() produces (rf_keymap.c); map keys must use these names.
# Its gesture keys (STOCK_GESTURE_KEYS) are not hard keys: they come from gesture entries only.
HUB_BUTTON_NAMES = (
    "Back", "Blue", "ChannelDown", "ChannelUp", "DirectionDown", "DirectionLeft", "DirectionRight",
    "DirectionUp", "DownArrow", "Dvr", "Exit", "FastForward", "Green", "Guide", "Ha1", "Ha2", "Ha3", "Ha4",
    "Info", "Live", "Menu", "MovieActivity", "MusicActivity", "Number0", "Number1", "Number2", "Number3",
    "Number4", "Number5", "Number6", "Number7", "Number8", "Number9", "NumberEnter", "NumberPlus", "Pause",
    "Play", "PowerOffActivity", "Record", "Red", "Rewind", "RockerDown", "RockerUp", "Select", "Stop",
    "UpArrow", "VolumeDown", "VolumeMute", "VolumeUp", "WatchTVActivity", "Yellow",
)
_HUB_BUTTON_BY_LOWER = {n.lower(): n for n in HUB_BUTTON_NAMES}

# Stock MapList ButtonKey names that differ from hub_rf's names (compared case-insensitively).
# The home control keys of the Elite and Companion (the four light and plug keys and the +/- rocker)
# are HomeControl1..4, HomeControlPlus and HomeControlMinus in stock; the remotes send them as the
# codes hub_rf names Ha1..Ha4, RockerUp and RockerDown (rf_keymap.c, remote/remote_input.c).
STOCK_BUTTON_KEY_ALIASES = {
    "prevchannel": "Back",
    "homecontrol1": "Ha1", "homecontrol2": "Ha2", "homecontrol3": "Ha3", "homecontrol4": "Ha4",
    "homecontrolplus": "RockerUp", "homecontrolminus": "RockerDown",
}

# The stock touchscreen remote builds an activity's number pad from its soft buttons of
# FunctionGroupType 2, by command name (case-insensitive). hub_rf has the pad's keys as the hard
# keys Number0..Number9, NumberPlus (the dash key) and NumberEnter of the activity's key map.
STOCK_NUMPAD_GROUP = 2
STOCK_NUMPAD_KEYS = {str(d): f"Number{d}" for d in range(10)}
STOCK_NUMPAD_KEYS.update({n: "NumberPlus" for n in ("-", ".", "*", "numberplus")})
STOCK_NUMPAD_KEYS.update({n: "NumberEnter" for n in ("enter", "numberenter", "#", "ent")})
# An activity's StartScreen in the stock ActivityList: the page the stock touchscreen remote opens
# it on. "Commands" (the usual one) is its commands; "Favorites" (a Watch TV activity) its
# favourite channels, which are its number pad when it has none. The remote map's "startPage"
# keeps that page: "favorites" when the activity's map has favourites, else "numpad" when its
# number pad came from its own soft buttons (the stock favourite channels are not imported, so a
# migrated Watch TV opens on its pad); an activity with neither opens on its commands. Real configs
# show "Commands" and "Favorites"; the pad names are taken as well.
STOCK_FAVORITES_START_SCREENS = {"favorites"}
STOCK_PAD_START_SCREENS = {"favorites", "numpad", "numberpad"}
# The same names in the stock remote's order, for the default keys of an activity without a map
STOCK_NUMPAD_DASH = ["-", ".", "*", "NumberPlus"]
STOCK_NUMPAD_ENTER = ["Enter", "NumberEnter", "#", "ENT"]

# The stock touchscreen remote's gesture pad: a GestureRemoteButton of an activity's map per gesture,
# its ButtonKey the gesture. hub_rf has the remote's gesture screen keys under the same names,
# including longPress (ButtonLongPressAction) and doublePress (ButtonDoublePressAction).
STOCK_GESTURE_KEYS = {n.lower(): n for n in ("SwipeUp", "SwipeDown", "SwipeLeft", "SwipeRight", "Tap")}
STOCK_GESTURE_REMOVED = 4  # ButtonState of a gesture the user cleared on the remote

# The config push carries 255 entries per remote (RF_BUTTON_LIST_MAX in rf_proto.h); room is kept
# for the activity start/stop keys, so 240 of them are on-screen buttons (rf_button_list.c)
SCREEN_BUTTONS_PER_REMOTE = 240

# Fallback map when a stock activity has no ButtonMap: hub button -> stock command names to try
DEFAULT_BUTTON_COMMANDS: Dict[str, List[str]] = {
    "VolumeUp": ["VolumeUp"], "VolumeDown": ["VolumeDown"], "VolumeMute": ["Mute", "VolumeMute"],
    "ChannelUp": ["ChannelUp", "PageUp"], "ChannelDown": ["ChannelDown", "PageDown"],
    "DirectionUp": ["DirectionUp"], "DirectionDown": ["DirectionDown"],
    "DirectionLeft": ["DirectionLeft"], "DirectionRight": ["DirectionRight"],
    "Select": ["Select", "OK"], "Back": ["Back", "Return", "PrevChannel"], "Exit": ["Exit"],
    "Menu": ["Menu"], "Guide": ["Guide"], "Info": ["Info"],
    "Play": ["Play"], "Pause": ["Pause"], "Stop": ["Stop"], "Rewind": ["Rewind"],
    "FastForward": ["FastForward"], "Record": ["Record"], "Dvr": ["DVR"], "Live": ["Live", "LiveTV"],
    "Red": ["Red"], "Green": ["Green"], "Yellow": ["Yellow"], "Blue": ["Blue"],
}
DEFAULT_BUTTON_COMMANDS.update({f"Number{i}": [str(i)] for i in range(10)})
DEFAULT_BUTTON_COMMANDS.update({"NumberPlus": STOCK_NUMPAD_DASH, "NumberEnter": STOCK_NUMPAD_ENTER})
VOLUME_BUTTONS = ("VolumeUp", "VolumeDown", "VolumeMute")
CHANNEL_BUTTONS = ("ChannelUp", "ChannelDown", "NumberPlus", "NumberEnter") + tuple(f"Number{i}" for i in range(10))

# Stock activity roles, in the order that picks the device controlling an activity
MAIN_ROLE_TYPES = (
    "PlayGameActivityRole", "PlayMovieActivityRole", "PlayMusicActivityRole", "SmartTVActivityRole",
    "ChannelChangingActivityRole", "DisplayActivityRole",
)


# The time zones the Hub knows by name (s_iana_mappings in payload/source/timezone_db.c, which looks
# them up in any case; the test compares the two). settings.json "timezone" takes one of them or a
# POSIX TZ string: the Hub runs another Area/City name as Central European time, and the API
# refuses it.
HUB_TIME_ZONES = (
    "UTC", "Etc/UTC", "Etc/GMT", "GMT", "Europe/Amsterdam", "Europe/Berlin", "Europe/Paris",
    "Europe/Rome", "Europe/Madrid", "Europe/Brussels", "Europe/Vienna", "Europe/Zurich",
    "Europe/Warsaw", "Europe/Prague", "Europe/Budapest", "Europe/Stockholm", "Europe/Oslo",
    "Europe/Copenhagen", "Europe/Belgrade", "Europe/Bratislava", "Europe/Ljubljana",
    "Europe/Zagreb", "Europe/London", "Europe/Dublin", "Europe/Lisbon", "Atlantic/Canary",
    "Atlantic/Faroe", "Atlantic/Madeira", "Atlantic/Reykjavik", "Europe/Athens", "Europe/Helsinki",
    "Europe/Kyiv", "Europe/Bucharest", "Europe/Sofia", "Europe/Riga", "Europe/Tallinn",
    "Europe/Vilnius", "Europe/Chisinau", "Europe/Istanbul", "Europe/Minsk", "Europe/Moscow",
    "Europe/Simferopol", "Europe/Samara", "Asia/Yekaterinburg", "Asia/Omsk", "Asia/Novosibirsk",
    "Asia/Krasnoyarsk", "Asia/Irkutsk", "Asia/Yakutsk", "Asia/Vladivostok", "Asia/Magadan",
    "Asia/Kamchatka", "America/New_York", "America/Detroit", "America/Toronto", "America/Montreal",
    "America/Chicago", "America/Winnipeg", "America/Denver", "America/Edmonton", "America/Phoenix",
    "America/Los_Angeles", "America/Vancouver", "America/Anchorage", "America/Juneau",
    "Pacific/Honolulu", "America/Halifax", "Atlantic/Bermuda", "America/Puerto_Rico",
    "America/St_Johns", "America/Mexico_City", "America/Cancun", "America/Havana",
    "America/Costa_Rica", "America/Guatemala", "America/Panama", "America/Bogota", "America/Lima",
    "America/Guayaquil", "America/Caracas", "America/La_Paz", "America/Santiago",
    "America/Asuncion", "America/Sao_Paulo", "America/Rio_de_Janeiro", "America/Buenos_Aires",
    "America/Montevideo", "Asia/Jerusalem", "Asia/Tel_Aviv", "Asia/Beirut", "Asia/Amman",
    "Asia/Damascus", "Asia/Baghdad", "Asia/Riyadh", "Asia/Kuwait", "Asia/Qatar", "Asia/Bahrain",
    "Asia/Dubai", "Asia/Muscat", "Asia/Tehran", "Asia/Kabul", "Asia/Karachi", "Asia/Tashkent",
    "Asia/Kolkata", "Asia/Colombo", "Asia/Kathmandu", "Asia/Dhaka", "Asia/Almaty", "Asia/Yangon",
    "Asia/Bangkok", "Asia/Jakarta", "Asia/Ho_Chi_Minh", "Asia/Singapore", "Asia/Hong_Kong",
    "Asia/Shanghai", "Asia/Taipei", "Asia/Manila", "Asia/Kuala_Lumpur", "Asia/Tokyo", "Asia/Seoul",
    "Australia/Perth", "Australia/Darwin", "Australia/Adelaide", "Australia/Brisbane",
    "Australia/Sydney", "Australia/Melbourne", "Australia/Hobart", "Australia/Lord_Howe",
    "Pacific/Auckland", "Pacific/Chatham", "Pacific/Fiji", "Pacific/Guam", "Africa/Casablanca",
    "Africa/Dakar", "Africa/Abidjan", "Africa/Accra", "Africa/Lagos", "Africa/Kinshasa",
    "Africa/Luanda", "Africa/Johannesburg", "Africa/Cairo", "Africa/Harare", "Africa/Maputo",
    "Africa/Nairobi", "Africa/Addis_Ababa",
)
# Other names of a zone the Hub knows, in lower case: older names (as the web app maps a browser's)
# and those of UTC, which the web app lists as "UTC"
TIME_ZONE_ALIASES = {
    "asia/calcutta": "Asia/Kolkata", "asia/katmandu": "Asia/Kathmandu", "asia/rangoon": "Asia/Yangon",
    "asia/saigon": "Asia/Ho_Chi_Minh", "europe/kiev": "Europe/Kyiv",
    "etc/utc": "UTC", "etc/gmt": "UTC", "gmt": "UTC",
}
# Where a stock Hub keeps its time zone: Context.json, Locale.UserTimeZone (the user's choice)
# and Locale.TimeZone, both in lower case ("europe/rome")
STOCK_CONTEXT_FILE = "Context.json"
STOCK_TIME_ZONE_KEYS = ("UserTimeZone", "TimeZone")

PRESS_MIN_REPEATS_MAX = 20  # config_sanitize.h PRESS_MIN_REPEATS_MAX


def _press_min_repeats(value: Any) -> Optional[int]:
    """A device's pressMinRepeats (frames an infrared press sends after the first), as the Hub's
    config_sanitize.c keeps it: an int or numeric text >= 0, at most 20. None (leave the field
    out, the Hub's default 3 applies) for a missing, negative or non-numeric value."""
    if value is None or isinstance(value, bool):
        return None
    if isinstance(value, float):
        if value != value:
            return None
        value = int(value)
    if isinstance(value, str):
        try:
            value = int(value.strip())
        except ValueError:
            return None
    if not isinstance(value, int) or value < 0:
        return None
    return min(value, PRESS_MIN_REPEATS_MAX)


def _int(value: Any, default: int, keep_zero: bool = False) -> int:
    """int(value or default) that does not raise: a value that is not a number gives default.

    Configs from other tools and from older firmware hold numbers as strings ("500") and
    sometimes text ("first"); one such value must not stop the whole migration. As with
    "value or default", an empty value (0, "", None) gives default, unless keep_zero is set,
    where only a missing value (None) does."""
    if value is None or isinstance(value, bool) or (not keep_zero and not value):
        return default
    if isinstance(value, int):
        return value
    try:
        return int(str(value).strip())
    except ValueError:
        try:
            return int(float(str(value).strip()))
        except ValueError:
            return default


# The key names hub_btstack sends with modifiers in front (docs/BLUETOOTH_HID_CODES.md, "Built-in
# Key Names"), by keyboard usage (page 07).
_KEY_NAMES: Dict[int, str] = {
    **{0x04 + i: chr(ord("a") + i) for i in range(26)},
    **{0x1E + i: str(i + 1) for i in range(9)},
    0x27: "0", 0x28: "enter", 0x29: "escape", 0x2A: "backspace", 0x2B: "tab", 0x2C: "space",
    0x2D: "minus", 0x2E: "equal", 0x2F: "leftbracket", 0x30: "rightbracket", 0x31: "backslash",
    0x33: "semicolon", 0x34: "apostrophe", 0x35: "grave", 0x36: "comma", 0x37: "period",
    0x38: "slash", 0x39: "capslock",
    **{0x3A + i: f"f{i + 1}" for i in range(12)},
    0x49: "insert", 0x4A: "keyboardhome", 0x4B: "pageup", 0x4C: "delete", 0x4D: "end",
    0x4E: "pagedown", 0x4F: "right", 0x50: "left", 0x51: "down", 0x52: "up",
    # Keypad Enter: the key of stock Alt+Enter (07440058). hub_btstack has no name for it; with a
    # modifier, the main Enter does the same on a PC
    0x58: "enter",
}
# A HID modifier byte's bits (left and right) as the key-name prefix hub_btstack reads, in the
# order it is written
_MODIFIER_PREFIXES = (("ctrl", 0x11), ("shift", 0x22), ("alt", 0x44), ("win", 0x88))


def _hid_code_parts(code: str) -> Tuple[Optional[Tuple[int, int]], int, bool, int]:
    """The key, the modifier byte, whether something was left unread, and the modifier bits read
    from a short bracket (an unverified form, issue #724) in a stock
    `G:HID 16 Bit:(..)(..)(..):N` code. Each bracket holds usages of eight (PPMMUUUU) or six
    (PPUUUU) hex digits. In the eight-digit form MM is the modifier byte (stock Win+1 is
    `0708001E`, Ctrl+Alt+9 `07550026`); a keyboard usage E0 to E7 is a modifier too, the first
    other usage the key. A usage of 0 is no key (stock Win alone is `07080000`). A bracket of one or
    two hex digits is a modifier byte."""
    key: Optional[Tuple[int, int]] = None
    mods = 0
    unread = False
    guessed = 0
    for body in re.findall(r"\(([^()]*)\)", code):
        digits = re.sub(r"[\s,]", "", body)
        if not digits:
            continue
        if not re.fullmatch(r"[0-9a-fA-F]+", digits):
            unread = True
            continue
        if len(digits) <= 2:
            mods |= int(digits, 16)
            guessed |= int(digits, 16)
            continue
        size = 8 if len(digits) % 8 == 0 else 6 if len(digits) % 6 == 0 else 0
        if not size:
            unread = True
            continue
        for i in range(0, len(digits), size):
            chunk = digits[i:i + size]
            page, usage = int(chunk[:2], 16), int(chunk[-4:], 16)
            if size == 8:
                mods |= int(chunk[2:4], 16)
            if usage == 0:
                continue
            if page == 0x07 and 0xE0 <= usage <= 0xE7:
                mods |= 1 << (usage - 0xE0)
            elif key is None:
                key = (page, usage)
            else:
                unread = True
    return key, mods, unread, guessed


def convert_hid_code_checked(code: str) -> Tuple[str, str]:
    """A stock HID code as harmony-ng stores it, and what to check in it ("" when nothing): a
    part that was lost, or a modifier read from a short bracket, an unverified form.

    A key without modifiers becomes `HID:<page>:<usage>`. A keyboard key with Ctrl, Shift, Alt or
    Win becomes the key name with them in front (`win+1`), which the Hub sends as typed: the
    `HID:` form has no field for a modifier (issue #724)."""
    if not code:
        return "", ""
    code = code.strip()
    if code.startswith("HID:"):
        return code, ""
    # e.g. G:HID(0x07, 0x0028) or similar
    m = re.search(r"0x([0-9a-fA-F]{2})\s*,\s*0x([0-9a-fA-F]{4})", code)
    if m:
        page, usage = m.group(1).upper(), m.group(2).upper()
        return f"HID:{page}:{usage}", ""
    if not code.upper().startswith("G:HID"):
        return code, ""
    # e.g. G:HID 16 Bit:()(07000027)():1 or (070027)
    key, mods, unread, guessed = _hid_code_parts(code)
    if key is None:
        if mods and not mods & (mods - 1) and not unread:
            # One modifier alone (stock "Windows" 07080000, "Alt" 070000E2): its own keyboard
            # usage, E0 (left Ctrl) to E7 (right GUI), which the Hub sends as a key
            return f"HID:07:{0xE0 + mods.bit_length() - 1:04X}", ""
        return code, ("its modifier (no key found)" if mods else "")
    page, usage = key
    hid = f"HID:{page:02X}:{usage:04X}"
    lost = "part of the code it could not read" if unread else ""
    if not mods:
        return hid, lost
    name = _KEY_NAMES.get(usage) if page == 0x07 else None
    prefixes = "".join(f"{p}+" for p, bits in _MODIFIER_PREFIXES if mods & bits)
    if name is None:
        return hid, f"its modifier {prefixes.rstrip('+')} (the key has no name to carry it)"
    if guessed and not lost:
        # The stock form of a modifier byte is not confirmed: say so, so a wrong guess shows up
        # in the migration report rather than only in use
        lost = f"modifier {prefixes.rstrip('+')} read from a short bracket of the stock code, check it"
    return prefixes + name, lost


def convert_hid_code(code: str) -> str:
    """Convert legacy raw hex or Logitech HID code to canonical HID:07:xxxx (a key with modifiers:
    its key name, `win+1`)."""
    return convert_hid_code_checked(code)[0]


def btstack_tlv_unpad(data: bytes) -> bytes:
    """A BTstack key file without the 1 or 2 zero bytes that a bundle exported before the Hub's
    base64 encoder padded with '=' (up to 4.0.1) decodes to; anything else as it is. The same rule
    as btstack_tlv_unpad() in payload/source/http_util.c, so both restore paths write the file the
    Hub exported."""
    if len(data) < 8 or data[:7] != b"BTstack":
        return data
    pos = 8
    while len(data) - pos >= 8:
        vlen = int.from_bytes(data[pos + 4:pos + 8], "big")
        if vlen > len(data) - pos - 8:
            return data
        pos += 8 + vlen
    rest = data[pos:]
    if 0 < len(rest) <= 2 and not any(rest):
        return data[:pos]
    return data


def _write_secret(path: str, data: bytes) -> None:
    """Write a file that holds a password or key readable by the owner only (0600)."""
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    os.chmod(path, 0o600)  # an existing file keeps its mode with O_CREAT
    with os.fdopen(fd, "wb") as f:
        f.write(data)


def _copy_secret(src: str, dst: str) -> None:
    with open(src, "rb") as f:
        _write_secret(dst, f.read())


def resolve_activity_icon(name: str, type_str: str) -> str:
    """Determine canonical activity icon from activity name and type."""
    combined = f"{name} {type_str}".lower()
    if any(k in combined for k in ["shield", "nvidia"]):
        return "shield.png"
    if any(k in combined for k in ["ps5", "playstation", "ps4", "ps3", "sony playstation"]):
        return "playstation.png"
    if any(k in combined for k in ["switch", "nintendo", "wii"]):
        return "switch.png"
    if any(k in combined for k in ["xbox", "one", "series"]):
        return "xbox.png"
    if any(k in combined for k in ["apple", "appletv", "atv"]):
        return "appletv.png"
    if any(k in combined for k in ["kodi", "media", "stream"]):
        return "kodi.png"
    if any(k in combined for k in ["tv", "television", "watch tv"]):
        return "watch_tv.png"
    if any(k in combined for k in ["movie", "cinema", "film"]):
        return "watch_movie.png"
    if any(k in combined for k in ["music", "listen", "audio", "stereo"]):
        return "listen_music.png"
    if any(k in combined for k in ["power", "off"]):
        return "power_off.png"
    return "generic.png"


def _stock_feature(item: Dict[str, Any], ftype: str) -> Dict[str, Any]:
    """Return the stock DeviceFeatures entry of the given __type (empty dict if absent)."""
    for f in item.get("DeviceFeatures") or []:
        if isinstance(f, dict) and f.get("__type") == ftype:
            return f
    return {}


def _stock_action_steps(actions: Any) -> List[Dict[str, Any]]:
    """Convert stock IRPressAction lists (power, input) into harmony-ng Command steps."""
    steps: List[Dict[str, Any]] = []
    for a in sorted([x for x in actions or [] if isinstance(x, dict)], key=lambda x: _int(x.get("Order"), 0)):
        cname = a.get("IRCommandName") or a.get("CommandName") or ""
        if not cname:
            continue
        dur = a.get("Duration")
        steps.append({"type": "Command", "command": cname, "delay": int(dur) if isinstance(dur, int) and dur > 0 else 0,
                      "order": len(steps)})
    return steps


def input_name_ok(name: Any) -> bool:
    """A device input name the Hub stores: 1 to 63 bytes of UTF-8, no control character
    (U+0000 to U+001F, U+007F to U+009F, as config_sanitize.c utf8_text_ok()), and no space at
    either end."""
    if not isinstance(name, str) or not name or name[0] == " " or name[-1] == " ":
        return False
    if len(name.encode("utf-8", "surrogatepass")) > DEVICE_INPUT_NAME_MAX:
        return False
    try:
        name.encode("utf-8")
    except UnicodeEncodeError:
        return False  # a lone surrogate
    return not any(ord(ch) < 0x20 or 0x7F <= ord(ch) <= 0x9F for ch in name)


def _fold(text: str) -> str:
    """Case folded as the Hub compares names (strcasecmp: ASCII letters only)."""
    return text.translate(_ASCII_LOWER)


_ASCII_LOWER = {c: c + 32 for c in range(ord("A"), ord("Z") + 1)}


def _command_named(commands: List[Dict[str, Any]], name: str) -> Optional[str]:
    """The stored name of the device's command the Hub would match by this name (case ignored)."""
    want = _fold(str(name))
    for c in commands:
        cname = c.get("name") if isinstance(c, dict) else None
        if isinstance(cname, str) and _fold(cname) == want:
            return cname
    return None


def clean_device_inputs(inputs: Any, commands: List[Dict[str, Any]]) -> List[Dict[str, str]]:
    """A device's "inputs" kept by the rules the Hub checks (entries it would drop are left out)."""
    out: List[Dict[str, str]] = []
    seen = set()
    for e in inputs if isinstance(inputs, list) else []:
        if len(out) >= DEVICE_INPUTS_MAX or not isinstance(e, dict):
            continue
        name, cmd = e.get("name"), e.get("command")
        if not input_name_ok(name) or _fold(name) in seen or not isinstance(cmd, str):
            continue
        stored = _command_named(commands, cmd)
        if stored is None:
            continue
        seen.add(_fold(name))
        out.append({"name": name, "command": stored})
    return out


def _direct_input_command(name: str) -> bool:
    """A command that selects an input by itself (InputHdmi2, InputTuner), not a key that opens or
    steps through a source menu (Input, InputSelect, Source)"""
    f = _fold(name)
    return f.startswith("input") and len(f) > len("input") and f not in STOCK_INPUT_MENU_KEYS


def _stock_input_is_walk(names: List[str]) -> bool:
    """A navigation key comes before any command that selects an input by itself: the sequence
    walks a source menu from where it opens, so what it selects depends on the current input. The
    Exit presses that open a sequence only close a menu."""
    anchored = False
    for i, n in enumerate(names):
        f = _fold(n)
        if f in STOCK_INPUT_MENU_CLOSERS and all(_fold(m) in STOCK_INPUT_MENU_CLOSERS for m in names[:i]):
            continue
        if _direct_input_command(n):
            anchored = True
        elif f in STOCK_INPUT_NAVIGATION and not anchored:
            return True
    return False


def _stock_input_macro_steps(steps: List[Dict[str, Any]], stored: List[str], delay: int) -> List[Dict[str, Any]]:
    """The macroSteps of a stock input's actions: each command, and between two commands the wait
    stock had after the first (its Duration, else the device's InputDelay, else 300 ms), as the
    input's activity steps waited"""
    out: List[Dict[str, Any]] = []
    for i, (st, name) in enumerate(zip(steps, stored)):
        out.append({"type": "command", "command": name})
        if i + 1 < len(steps):
            out.append({"type": "delay", "delay": st.get("delay") or delay})
    return out


def _free_command_name(commands: List[Dict[str, Any]], base: str) -> str:
    """base, or base with " 2", " 3", ... when the device has a command of that name (case ignored)"""
    name, n = base, 1
    while _command_named(commands, name) is not None:
        n += 1
        name = f"{base} {n}"
    return name


def _next_command_id(commands: List[Dict[str, Any]]) -> int:
    """A command id above every numeric id of the device"""
    ids = [int(c["id"]) for c in commands if isinstance(c, dict) and str(c.get("id", "")).lstrip("-").isdigit()]
    return max(ids) + 1 if ids else len(commands)


def stock_device_inputs(item: Dict[str, Any], commands: List[Dict[str, Any]], dev_name: str,
                        warnings: List[str]) -> List[Dict[str, str]]:
    """The device's input list from its stock InputFeature (Inputs[], a name and its actions).

    An input becomes an entry named as in stock. Its command is the command of its actions (sent
    once or repeated, as "HDMI 2" = InputHdmi2, InputHdmi2). An input of several commands whose
    earlier commands only close a menu takes the last one ("TV" = Exit, Exit, InputTv; "SmartHub"
    = Exit, delay, Exit, SmartHub), with a warning. Any other input of several commands that is a
    fixed sequence (an Onkyo's "FM" = InputTuner, InputFM; a TV's "AV" = Source, InputAv) becomes a
    device macro, "Input <name>", added to commands with the same commands and the waits stock had
    between them (docs/API.md 3.2: its steps go out in its place in an activity), and the entry
    names it. Left out with a warning: an input that walks through a source menu from where it
    opens (a navigation key before any command that selects an input by itself: "Source,
    DirectionDown, Select"; its result depends on the current input, roadmap 3.14 #735), an input
    whose only command is a navigation key, an input without actions, one with a command that was
    not migrated, one of more steps than a macro holds, inputs with different names that end up
    with the same command or the same sequence (HDMI 1 = Source, HDMI 2 = Source, Source: that
    command cannot select each of them), and every input of a device that cycles through a Source
    key (InputType 4). Their steps still come from the activities (stock_input_steps)."""
    feat = _stock_feature(item, "InputFeature")
    raw = [x for x in feat.get("Inputs") or [] if isinstance(x, dict)]
    if not raw:
        return []
    if feat.get("InputType") == 4:
        warnings.append(f"device '{dev_name}': {len(raw)} inputs not migrated as its input list "
                        f"(stock InputType 4 cycles through one key)")
        return []
    input_delay = _int(feat.get("InputDelay"), 0)
    input_delay = input_delay if input_delay > 0 else DEFAULT_INPUT_STEP_DELAY_MS
    # (name, stored command or None for a macro, stock commands, key that selects it, macro steps)
    cands: List[Tuple[str, Optional[str], List[str], str, Optional[List[Dict[str, Any]]]]] = []
    seen: Dict[str, str] = {}
    for inp in raw:
        iname = str(inp.get("InputName") or "").strip()
        if not iname:
            continue
        steps = _stock_action_steps(inp.get("Actions"))
        names = [st["command"] for st in steps]
        distinct = {_fold(n) for n in names}
        key = "\x00".join(_fold(n) for n in names)
        if _fold(iname) in seen:
            if names and seen[_fold(iname)] in (key, _fold(names[-1])):
                continue  # the same input listed twice
            warnings.append(f"device '{dev_name}': input '{iname}' listed twice, the second left out")
            continue
        if not input_name_ok(iname):
            warnings.append(f"device '{dev_name}': input '{iname[:70]}' left out (a name is 1 to 63 bytes "
                            f"without control characters)")
            continue
        if not distinct:
            warnings.append(f"device '{dev_name}': input '{iname}' not in its input list (no command)")
            continue
        last = _fold(names[-1])
        closers_only = all(_fold(n) in STOCK_INPUT_MENU_CLOSERS for n in names if _fold(n) != last)
        if (len(distinct) == 1 or closers_only) and last not in STOCK_INPUT_NAVIGATION:
            stored = _command_named(commands, names[-1])
            if stored is None:
                warnings.append(f"device '{dev_name}': input '{iname}' not in its input list "
                                f"(command '{names[-1]}' not migrated)")
                continue
            seen[_fold(iname)] = _fold(stored)
            cands.append((iname, stored, names, _fold(stored), None))
            continue
        if len(distinct) == 1 or _stock_input_is_walk(names):
            warnings.append(f"device '{dev_name}': input '{iname}' not in its input list (stock sends "
                            f"{', '.join(names)}: not one command that selects it)")
            continue
        stored_all = [_command_named(commands, n) for n in names]
        missing = [n for n, st in zip(names, stored_all) if st is None]
        if missing:
            warnings.append(f"device '{dev_name}': input '{iname}' not in its input list "
                            f"(command '{missing[0]}' not migrated)")
            continue
        macro = _stock_input_macro_steps(steps, [str(x) for x in stored_all], input_delay)
        if len(macro) > MACRO_STEPS_MAX:
            warnings.append(f"device '{dev_name}': input '{iname}' not in its input list (stock sends "
                            f"{len(names)} commands, more than a macro of {MACRO_STEPS_MAX} steps holds)")
            continue
        seen[_fold(iname)] = key
        cands.append((iname, None, names, key, macro))
    # Inputs with different names that end up with the same command or sequence (HDMI 1 = Source,
    # HDMI 2 = Source, Source) are all left out: that command cannot select each of them.
    sharing: Dict[str, List[str]] = {}
    for iname, _, _, key, _ in cands:
        sharing.setdefault(key, []).append(iname)
    out: List[Dict[str, str]] = []
    for iname, stored, names, key, macro in cands:
        group = sharing[key]
        if len(group) > 1:
            if iname == group[0]:
                listed = ", ".join("'" + n + "'" for n in group)
                sends = stored if stored is not None else ", ".join(names)
                warnings.append(f"device '{dev_name}': inputs {listed} not in its "
                                f"input list (all send {sends}: one command cannot select each of them)")
            continue
        if len(out) >= DEVICE_INPUTS_MAX:
            warnings.append(f"device '{dev_name}': input '{iname}' left out (at most {DEVICE_INPUTS_MAX} inputs)")
            continue
        if macro is not None:
            stored = _free_command_name(commands, STOCK_INPUT_MACRO_PREFIX + iname)
            commands.append({"name": stored, "id": _next_command_id(commands), "keyCode": "", "raw": "",
                             "transport": "macro", "macroSteps": macro})
            warnings.append(f"device '{dev_name}': input '{iname}' is the new command '{stored}', a macro "
                            f"of what stock sends ({', '.join(names)})")
        elif len({_fold(n) for n in names}) > 1:
            warnings.append(f"device '{dev_name}': input '{iname}' takes its last command, {stored} "
                            f"(stock sends {', '.join(names)}; the commands before it are not kept)")
        out.append({"name": iname, "command": str(stored)})
    return out


def _stock_ip_plugin(manufacturer: str, model: str) -> Optional[str]:
    """The Harmony-NG plugin that sends a stock network device's commands, or None."""
    words = f"{manufacturer} {model}".lower()
    return next((pid for word, pid in STOCK_IP_PLUGINS.items() if word in words), None)


def _stock_command_transport(bits: int, plugin_id: Optional[str]) -> Optional[str]:
    """The Harmony-NG transport of a stock TransportType bitmask (IR first, then Bluetooth, then a
    plugin), or None when this firmware has none for it."""
    if bits & TRANSPORT_IR:
        return "ir"
    if bits & TRANSPORT_BT:
        return "bt"
    if bits & TRANSPORT_IP and plugin_id:
        return "plugin"
    return None


def _stock_transport_label(bits: int) -> str:
    if bits & TRANSPORT_IR:
        return "IR"
    if bits & TRANSPORT_BT:
        return "Bluetooth"
    if bits & TRANSPORT_IP:
        return "network"
    if bits & TRANSPORT_BT_CLASSIC:
        return "classic Bluetooth"
    if bits & TRANSPORT_RF_DONGLE:
        return "RF dongle"
    return f"transport {bits}"


def _dropped_reason(bits: int, plugin_id: Optional[str]) -> str:
    if bits & TRANSPORT_IP and not plugin_id:
        return "no Harmony-NG plugin for this device"
    if bits & (TRANSPORT_IR | TRANSPORT_BT | TRANSPORT_IP):
        return "transport not migrated for this device"
    return "transport not supported"


def migrate_stock_devices(device_list_path: str, function_list_path: Optional[str] = None,
                          warnings: Optional[List[str]] = None,
                          dropped: Optional[List[Dict[str, Any]]] = None) -> Dict[str, Any]:
    """Convert stock Logitech DeviceList.json to canonical devices.json.

    The stock commands left out (a transport Harmony-NG has no equivalent for) are appended to
    dropped, when given, with their device, name, TransportType and stock KeyCode."""
    if warnings is None:
        warnings = []
    with open(device_list_path, "r", encoding="utf-8") as f:
        stock = json.load(f)

    # Optional function list map for resolving IR labels if needed
    fn_map = {}
    if function_list_path and os.path.isfile(function_list_path):
        try:
            with open(function_list_path, "r", encoding="utf-8") as ff:
                fns = json.load(ff).get("Function", [])
                for fn in fns:
                    fid = str(fn.get("Id-") or fn.get("Id") or "")
                    if fid:
                        fn_map[fid] = fn.get("Name", "")
        except Exception:
            pass

    dwf = stock.get("DevicesWithFeatures", [])
    clean_devices = []

    for item in dwf:
        d = item.get("Device")
        if not d:
            continue
        raw_id = str(d.get("Id-") or d.get("Id") or "").strip()
        if not raw_id:
            continue

        name = d.get("Name") or d.get("FriendlyName") or "Device"
        mfg = d.get("Manufacturer") or ""
        mdl = d.get("Model") or ""
        disp_type = d.get("DeviceTypeDisplayName") or d.get("Type") or ""
        transport = _int(d.get("Transport"), TRANSPORT_IR)
        is_mqtt = "mqtt" in disp_type.lower()
        plugin_id = _stock_ip_plugin(mfg, mdl)
        # (index in the stock list, command): the index is the id of a command without one
        raw_cmds = [(i, c) for i, c in enumerate(item.get("Commands") or []) if isinstance(c, dict) and c.get("Name")]

        # Each command goes over the transport of its own TransportType (the device's when it has
        # none). A device left with more than one transport becomes a Combined device
        # (docs/API.md 3.10) with IR first, so steps and keys that name no transport stay on IR;
        # commands of a transport Harmony-NG has no equivalent for are left out and listed.
        default_tr = _stock_command_transport(transport, plugin_id)
        cmd_trs: List[Optional[str]] = []
        for _, c in raw_cmds:
            ctt = c.get("TransportType")
            if is_mqtt:
                cmd_trs.append("mqtt")
            elif isinstance(ctt, int) and not isinstance(ctt, bool) and ctt:
                cmd_trs.append(_stock_command_transport(ctt, plugin_id))
            else:
                cmd_trs.append(default_tr)
        used = {t for t in cmd_trs if t}
        if not used and default_tr:
            used = {default_tr}
        transports = [t for t in ("ir", "bt", "plugin") if t in used]
        if is_mqtt:
            transports = []
        elif not transports:
            # nothing this firmware can send: keep the old guess, so the device and its settings
            # are there to fill in
            is_bt = "bluetooth" in disp_type.lower()
            transports = ["bt" if is_bt else "ir"]
            warnings.append(f"device '{name}': unsupported stock transport {transport}, migrated as {'BT' if is_bt else 'IR'}")
            # a command without its own TransportType follows the device
            cmd_trs = [t if t or _int(c.get("TransportType"), 0) else transports[0]
                       for t, (_, c) in zip(cmd_trs, raw_cmds)]
        combined = len(transports) > 1
        is_bt = transports == ["bt"]
        is_plugin = transports == ["plugin"]
        if combined:
            clean_type = "Combined"
        elif is_mqtt:
            clean_type = "MQTT"
        elif is_bt:
            clean_type = "BT"
        elif is_plugin:
            clean_type = f"plugin:{plugin_id}"
        else:
            clean_type = "IR"

        cp = d.get("ControlPort")
        control_port = _int(cp, 7, keep_zero=True)
        # A stock IR device with ControlPort 0 was sent by the handheld remote only: the
        # "RF remote" output (bit 0x80, IR_PORT_REMOTE). Only here, from a stock
        # account: in a Harmony-NG config 0 means "no outputs" on purpose.
        if clean_type == "IR" and control_port == 0:
            control_port = 0x80

        inter_device = _int(d.get("InterDeviceDelay"), 500)
        inter_key = _int(d.get("InterKeyDelay"), 100)
        hold_inter_key = _int(d.get("HoldInterKeyDelay"), 200)
        default_inter = _int(d.get("DefaultInterDeviceDelay"), 500)
        power = _stock_feature(item, "PowerFeature")
        power_on_delay = _int(power.get("PowerOnDelay") or d.get("PowerOnDelay"), 1500)

        bdaddr = d.get("BTAddress") or ""

        # Commands
        clean_cmds = []
        has_connect, has_disconnect = False, False
        skipped: Dict[int, List[str]] = {}
        lost_parts: List[str] = []
        plugin_cmds = 0

        for (idx, c), ctr in zip(raw_cmds, cmd_trs):
            cname = c.get("Name") or ""
            if not is_mqtt and (ctr is None or ctr not in transports):
                # e.g. the Bluetooth commands of a PS3 (classic Bluetooth), or the network commands
                # of a device no plugin sends to
                ctt = _int(c.get("TransportType"), transport)
                skipped.setdefault(ctt, []).append(cname)
                if dropped is not None:
                    dropped.append({"device": name, "command": cname, "transportType": ctt,
                                    "keyCode": c.get("KeyCode") or "", "reason": _dropped_reason(ctt, plugin_id)})
                continue
            if cname.lower() == "connect":
                has_connect = True
            if cname.lower() == "disconnect":
                has_disconnect = True

            cmd_obj: Dict[str, Any] = {"name": cname, "id": c.get("Id") or c.get("Id-") or idx}
            if ctr == "plugin":
                # the plugin takes the stock command name as its key
                cmd_obj["keyCode"] = cmd_obj["raw"] = f"PLUGIN:{plugin_id}:{cname}"
                plugin_cmds += 1
            else:
                key_code, key_lost = convert_hid_code_checked(c.get("KeyCode") or "")
                raw_str, raw_lost = convert_hid_code_checked(c.get("Raw") or "")
                if key_lost or raw_lost:
                    lost_parts.append(f"{cname} ({key_lost or raw_lost})")
                cmd_obj["keyCode"] = key_code
                cmd_obj["raw"] = raw_str
            if combined:
                cmd_obj["transport"] = ctr
                if ctr == "plugin":
                    cmd_obj["plugin"] = plugin_id
            # No "repeats": stock keeps the count of a press per device (PressMinRepeats, written
            # to the device's "pressMinRepeats" below), not per command, and a held key repeats
            # on the Hub by itself.
            if ctr == "ir":
                cmd_obj["port"] = control_port

            clean_cmds.append(cmd_obj)

        # A Combined device gets Connect and Disconnect from the Hub while "bt" is listed
        if is_bt:
            if not has_connect:
                clean_cmds.append({"name": "Connect", "id": 9001, "keyCode": "CONNECT", "raw": "CONNECT"})
            if not has_disconnect:
                clean_cmds.append({"name": "Disconnect", "id": 9002, "keyCode": "DISCONNECT", "raw": "DISCONNECT"})

        for ctt, names in sorted(skipped.items()):
            warnings.append(f"device '{name}': {len(names)} {_stock_transport_label(ctt)} commands not migrated "
                            f"({_dropped_reason(ctt, plugin_id)}; listed in {DROPPED_COMMANDS_FILE}): {', '.join(names)}")
        if combined:
            warnings.append(f"device '{name}': stock transport {transport}, migrated as a Combined device "
                            f"({', '.join(transports)})")
        if plugin_cmds:
            warnings.append(f"device '{name}': {plugin_cmds} network commands migrated for the {plugin_id} plugin: "
                            f"install it and set the device's address in its plugin settings")
        if lost_parts:
            warnings.append(f"device '{name}': {len(lost_parts)} commands to check, their stock code was not "
                            f"fully kept or partly guessed: {', '.join(lost_parts)}")

        # Power: stock keeps it in the PowerFeature. Discrete on/off actions become the device's
        # power sequences; a toggle-only device keeps empty sequences so harmony-ng falls back to
        # its PowerToggle/Power command.
        p_on = _stock_action_steps(power.get("PowerOnActions"))
        p_off = _stock_action_steps(power.get("PowerOffActions"))
        toggle = _stock_action_steps(power.get("PowerToggleActions"))
        if toggle and not p_on and not p_off and toggle[0]["command"].lower() not in ("powertoggle", "power"):
            p_on, p_off = toggle, [dict(st) for st in toggle]
        is_always_on = bool(power.get("IsPowerAlwaysOn"))

        dev_obj: Dict[str, Any] = {
            "id": raw_id,
            "name": name,
            "manufacturer": mfg,
            "model": mdl,
            "type": clean_type,
            "controlPort": control_port,
            "icon": "",
            "interDeviceDelay": inter_device,
            "interKeyDelay": inter_key,
            "holdInterKeyDelay": hold_inter_key,
            "defaultInterDeviceDelay": default_inter,
            "powerOnDelay": power_on_delay,
            "isPowerAlwaysOn": is_always_on,
            "bdaddr": bdaddr,
            "btHost": bdaddr,
            "btAutoReconnect": 1 if is_bt else -1,
            "btReconnectDurationSec": 0,
            "btReconnectDelaySec": -1,
            "btTriggerDeviceId": "",
            "btTriggerCommandName": "",
            "powerOnSequence": p_on,
            "powerOffSequence": p_off,
            "commands": clean_cmds
        }
        if combined:
            dev_obj["transports"] = transports
        if "plugin" in transports:
            dev_obj["plugin"] = plugin_id
            dev_obj["config"] = {}

        # Frames a press sends after the first, from the account: kept only when the account has
        # a value (stock uses 3 without one, and so does the Hub without the field)
        press_min = d.get("PressMinRepeats")
        if isinstance(press_min, int) and not isinstance(press_min, bool) and press_min >= 0 and ("ir" in transports or is_mqtt):
            dev_obj["pressMinRepeats"] = min(press_min, PRESS_MIN_REPEATS_MAX)

        if is_mqtt:
            dev_obj["mqttEnabled"] = True
            dev_obj["mqttTopic"] = "{base_topic}/button/{device}/{command}"
            dev_obj["mqttPulseMs"] = 1000

        inputs = stock_device_inputs(item, clean_cmds, name, warnings)
        if inputs:
            dev_obj["inputs"] = inputs

        clean_devices.append(dev_obj)

    return {"devices": clean_devices}


def load_stock_device_inputs(device_list_path: Optional[str]) -> Dict[str, Dict[str, Any]]:
    """Read each stock device's InputFeature: {stock_device_id: {"delay": ms, "type": n, "inputs": {name: steps}}}."""
    out: Dict[str, Dict[str, Any]] = {}
    if not device_list_path or not os.path.isfile(device_list_path):
        return out
    with open(device_list_path, "r", encoding="utf-8") as f:
        stock = json.load(f)
    for item in stock.get("DevicesWithFeatures", []):
        d = item.get("Device") or {}
        did = str(d.get("Id-") or d.get("Id") or "").strip()
        feat = _stock_feature(item, "InputFeature")
        if not did or not feat:
            continue
        inputs = {}
        for inp in feat.get("Inputs") or []:
            iname = str(inp.get("InputName") or "").strip()
            if iname and iname.lower() not in inputs:
                inputs[iname.lower()] = _stock_action_steps(inp.get("Actions"))
        out[did] = {"delay": _int(feat.get("InputDelay"), 0), "type": feat.get("InputType"), "inputs": inputs,
                    "name": d.get("Name") or did}
    return out


def _sorted_roles(a: Dict[str, Any]) -> List[Dict[str, Any]]:
    roles = [r for r in a.get("Roles") or [] if isinstance(r, dict)]
    return sorted(roles, key=lambda r: _int(r.get("PowerOnOrder") or r.get("order"), 999))


def _role_device(r: Dict[str, Any]) -> str:
    return str(r.get("DeviceId-") or r.get("DeviceId") or r.get("deviceId") or "").strip()


def _input_macro(dev: Optional[Dict[str, Any]], iname: str) -> Optional[str]:
    """The macro command of the device's input of this name (stock_device_inputs made it), or None"""
    if not dev:
        return None
    for e in dev.get("inputs") or []:
        if isinstance(e, dict) and _fold(str(e.get("name") or "")) == _fold(iname):
            for c in dev.get("commands") or []:
                if isinstance(c, dict) and c.get("name") == e.get("command") and c.get("transport") == "macro":
                    return str(c["name"])
    return None


def stock_input_steps(a: Dict[str, Any], device_inputs: Dict[str, Dict[str, Any]],
                      warnings: List[str], devices: Optional[Dict[str, Dict[str, Any]]] = None) -> List[Dict[str, Any]]:
    """Build the steps that select each role's input (Roles[].SelectedInput), in power-on order.
    devices: the migrated devices by stock id; an input that became a device macro there
    (stock_device_inputs) is one step that sends the macro, else the input's actions are the steps."""
    steps: List[Dict[str, Any]] = []
    done = set()
    for r in _sorted_roles(a):
        did = _role_device(r)
        sel = r.get("SelectedInput") or {}
        iname = str(sel.get("Name") or "").strip() if isinstance(sel, dict) else ""
        if not did or not iname or did in done:
            continue
        done.add(did)
        dev_inp = device_inputs.get(did)
        if not dev_inp:
            continue
        actions = dev_inp["inputs"].get(iname.lower())
        if not actions:
            warnings.append(f"activity '{a.get('Name')}': input '{iname}' on '{dev_inp['name']}' not migrated "
                            f"(no direct input commands, stock InputType {dev_inp['type']})")
            continue
        delay = dev_inp["delay"] if dev_inp["delay"] > 0 else DEFAULT_INPUT_STEP_DELAY_MS
        macro = _input_macro((devices or {}).get(did), iname)
        if macro:
            steps.append({"type": "Command", "deviceId": did, "command": macro,
                          "delay": actions[-1]["delay"] or delay})
            continue
        for st in actions:
            steps.append({"type": "Command", "deviceId": did, "command": st["command"],
                          "delay": st["delay"] or delay})
    return steps


def stock_activity_roles(activity_list_path: str, id_map: Dict[str, str]) -> Dict[str, Dict[str, str]]:
    """Return {new_activity_id: {role __type: stock_device_id}} from ActivityList.json."""
    with open(activity_list_path, "r", encoding="utf-8") as f:
        stock = json.load(f)
    arr = stock.get("Activities") or (stock if isinstance(stock, list) else [])
    out: Dict[str, Dict[str, str]] = {}
    for entry in arr:
        a = entry.get("Activity") if isinstance(entry, dict) and "Activity" in entry else entry
        if not isinstance(a, dict):
            continue
        new_id = id_map.get(str(a.get("Id-") or a.get("Id") or "").strip())
        if not new_id:
            continue
        roles: Dict[str, str] = {}
        for r in _sorted_roles(a):
            if r.get("__type") and _role_device(r):
                roles.setdefault(str(r["__type"]), _role_device(r))
        out[new_id] = roles
    return out


def stock_activity_start_screens(activity_list_path: str, id_map: Dict[str, str]) -> Dict[str, str]:
    """Return {new_activity_id: StartScreen} from ActivityList.json (the activities that have one)."""
    with open(activity_list_path, "r", encoding="utf-8") as f:
        stock = json.load(f)
    arr = stock.get("Activities") or (stock if isinstance(stock, list) else [])
    out: Dict[str, str] = {}
    for entry in arr:
        a = entry.get("Activity") if isinstance(entry, dict) and "Activity" in entry else entry
        if not isinstance(a, dict):
            continue
        new_id = id_map.get(str(a.get("Id-") or a.get("Id") or "").strip())
        screen = a.get("StartScreen")
        if new_id and isinstance(screen, str) and screen:
            out[new_id] = screen
    return out


def _stock_activity_actions(actions: Optional[List[Dict[str, Any]]]) -> List[Dict[str, Any]]:
    """The Hub runs steps in array order. Stock exports can list them in creation order."""
    def run_order(item):
        index, action = item
        order = action.get("ActionOrder")
        return _int(action.get("Order") if order is None else order, index, keep_zero=True)

    steps = []
    for _, action in sorted(enumerate(actions or []), key=run_order):
        # Only a stock delay's Duration is in seconds. Explicit delays are already ms.
        if action.get("__type") == "DelayActivityAction":
            delay = next((action[k] for k in ("delay", "delay_ms", "delayMs", "Delay")
                          if action.get(k) is not None), None)
            if delay is None:
                try:
                    delay = max(0, round(float(str(action.get("Duration"))) * 1000))
                except (ValueError, OverflowError):
                    delay = 0
            action = {**action, "delay": delay}
        steps.append(action)
    return steps


def migrate_stock_activities(activity_list_path: str, device_list_path: Optional[str] = None,
                             warnings: Optional[List[str]] = None,
                             devices_obj: Optional[Dict[str, Any]] = None) -> Tuple[Dict[str, Any], Dict[str, str]]:
    """Convert stock Logitech ActivityList.json to canonical activities.json with short IDs.

    With device_list_path, each activity's start sequence first selects the inputs from its
    roles (Roles[].SelectedInput, using the devices' InputFeature actions), then runs the
    stock EnterActions. With devices_obj (migrate_stock_devices() of the same DeviceList.json,
    before its ids are shortened), an input that became a device macro is selected by that macro.

    Returns:
        (canonical_activities_dict, id_mapping_dict)
    """
    if warnings is None:
        warnings = []
    device_inputs = load_stock_device_inputs(device_list_path)
    devices = {str(d.get("id")): d for d in (devices_obj or {}).get("devices", []) if isinstance(d, dict)}
    with open(activity_list_path, "r", encoding="utf-8") as f:
        stock = json.load(f)

    arr = stock.get("Activities") or (stock if isinstance(stock, list) else [])
    clean_activities = []
    id_map: Dict[str, str] = {}
    next_short_id = 1

    for entry in arr:
        a = entry.get("Activity") if isinstance(entry, dict) and "Activity" in entry else entry
        if not isinstance(a, dict):
            continue

        old_id = str(a.get("Id-") or a.get("Id") or "").strip()
        if not old_id or old_id == "0":
            continue

        if old_id == "-1":
            new_id = "-1"
        else:
            new_id = str(next_short_id)
            next_short_id += 1
        id_map[old_id] = new_id

        name = a.get("Name") or ("PowerOff" if new_id == "-1" else "Activity")
        disp_type = a.get("SuggestedDisplay") or a.get("Type") or "Generic"
        order = _int(a.get("ActivityOrder") or a.get("Order"), 0)
        icon = a.get("Icon") or resolve_activity_icon(name, disp_type)

        # deviceIds: sort roles by PowerOnOrder
        roles = a.get("Roles") or []
        sorted_roles = sorted(roles, key=lambda r: _int(r.get("PowerOnOrder") or r.get("order"), 999))
        dev_ids = []
        for r in sorted_roles:
            did = str(r.get("DeviceId-") or r.get("DeviceId") or r.get("deviceId") or "").strip()
            if did and did not in dev_ids:
                dev_ids.append(did)

        # Start sequence: inputs from the roles, then the stock EnterActions
        start_seq = a.get("startSequence") or a.get("StartSequence") or _stock_activity_actions(a.get("EnterActions"))
        norm_start = []
        for st in stock_input_steps(a, device_inputs, warnings, devices):
            st.update({"id": 9000 + len(norm_start), "order": len(norm_start)})
            norm_start.append(st)
        for idx, s in enumerate(start_seq):
            cname = s.get("command") or s.get("CommandName") or s.get("Command") or ""
            stype = s.get("type") or s.get("Type") or ""
            is_sw = (stype.lower() in ["switched", "activityswitched"] or cname.lower() == "switched")
            is_dl = (stype.lower() == "delay" or s.get("__type") == "DelayActivityAction" or not is_sw and stype.lower() == "delay")
            raw_del = s.get("delay")
            if raw_del is None:
                raw_del = s.get("delay_ms") or s.get("delayMs") or s.get("Delay") or s.get("Duration") or 0
            del_val = int(raw_del) if str(raw_del).isdigit() else 0

            step_type = "Switched" if is_sw else ("Delay" if is_dl else "Command")
            step_obj = {
                "id": s.get("Id") or s.get("id") or idx,
                "type": step_type,
                "deviceId": str(s.get("DeviceId-") or s.get("DeviceId") or s.get("deviceId") or "0"),
                "command": "Switched" if is_sw else cname,
                "delay": del_val,
                "order": len(norm_start)
            }
            norm_start.append(step_obj)

        # Stop sequence
        stop_seq = a.get("stopSequence") or a.get("StopSequence") or _stock_activity_actions(a.get("LeaveActions"))
        norm_stop = []
        for idx, s in enumerate(stop_seq):
            cname = s.get("command") or s.get("CommandName") or s.get("Command") or ""
            stype = s.get("type") or s.get("Type") or ""
            is_sw = (stype.lower() in ["switched", "activityswitched"] or cname.lower() == "switched")
            is_dl = (stype.lower() == "delay" or s.get("__type") == "DelayActivityAction" or not is_sw and stype.lower() == "delay")
            raw_del = s.get("delay")
            if raw_del is None:
                raw_del = s.get("delay_ms") or s.get("delayMs") or s.get("Delay") or s.get("Duration") or 0
            del_val = int(raw_del) if str(raw_del).isdigit() else 0

            step_type = "Switched" if is_sw else ("Delay" if is_dl else "Command")
            step_obj = {
                "id": s.get("Id") or s.get("id") or idx,
                "type": step_type,
                "deviceId": str(s.get("DeviceId-") or s.get("DeviceId") or s.get("deviceId") or "0"),
                "command": "Switched" if is_sw else cname,
                "delay": del_val,
                "order": idx
            }
            norm_stop.append(step_obj)

        clean_activities.append({
            "id": new_id,
            "name": name,
            "type": disp_type,
            "icon": icon,
            "order": order,
            "deviceIds": dev_ids,
            "startSequence": norm_start,
            "stopSequence": norm_stop
        })

    return {"activities": clean_activities}, id_map


# Keys whose value is a device id: steps, power sequences, Bluetooth trigger, remote map buttons
DEVICE_REF_KEYS = ("deviceId", "DeviceId", "DeviceId-", "btTriggerDeviceId", "targetDevice")


def rf_id_too_long(device_id: Any) -> bool:
    """True when the id does not fit the RF device id field (bytes, not characters)."""
    return len(str(device_id).encode("utf-8")) > RF_DEVICE_ID_MAX


def _remap_device_refs(obj: Any, dev_map: Dict[str, str]) -> Any:
    """Recursively rewrite device id references (deviceId / DeviceId / DeviceId- keys)."""
    if isinstance(obj, dict):
        out = {}
        for k, v in obj.items():
            if k in DEVICE_REF_KEYS and str(v) in dev_map:
                out[k] = dev_map[str(v)]
            else:
                out[k] = _remap_device_refs(v, dev_map)
        return out
    if isinstance(obj, list):
        return [_remap_device_refs(v, dev_map) for v in obj]
    return obj


def apply_device_id_map(devices_obj: Dict[str, Any], activities_obj: Optional[Dict[str, Any]],
                        dev_map: Dict[str, str]) -> None:
    """Rewrite device ids (old -> new) in the devices and every reference to them in the
    devices (power sequences, Bluetooth trigger) and the activities, in place."""
    if not dev_map:
        return
    devices_obj["devices"] = [_remap_device_refs(d, dev_map) for d in devices_obj.get("devices", [])]
    for d in devices_obj["devices"]:
        old_id = str(d.get("id", ""))
        if old_id in dev_map:
            d["id"] = dev_map[old_id]

    if activities_obj:
        acts = []
        for a in activities_obj.get("activities", []):
            a = _remap_device_refs(a, dev_map)
            a["deviceIds"] = [dev_map.get(str(did), str(did)) for did in a.get("deviceIds", [])]
            acts.append(a)
        activities_obj["activities"] = acts


def shorten_stock_device_ids(devices_obj: Dict[str, Any], activities_obj: Optional[Dict[str, Any]]) -> Dict[str, str]:
    """Replace stock Logitech device ids ("75563901") with short ids ("1", "2", ...), like activities.

    The RF protocol only carries the first 4 characters of a device id, so long ids never
    match on the Hub. Rewrites the devices and every reference in the activities in place
    and returns the old -> new id map.
    """
    dev_map: Dict[str, str] = {}
    next_id = 1
    for d in devices_obj.get("devices", []):
        old_id = str(d.get("id", ""))
        if not old_id:
            continue
        dev_map[old_id] = str(next_id)
        next_id += 1
    apply_device_id_map(devices_obj, activities_obj, dev_map)
    return dev_map


def _button_entry(device_id: str, command: str) -> Dict[str, Any]:
    """One button in the flat map format hub_rf reads (activities -> id -> button name -> entry)."""
    return {"type": "command", "action": "device_cmd", "deviceId": str(device_id), "command": command}


def _find_command(dev: Optional[Dict[str, Any]], candidates: List[str]) -> Optional[str]:
    if not dev:
        return None
    names = {str(c.get("name", "")).lower(): c.get("name") for c in dev.get("commands", [])}
    for cand in candidates:
        if cand.lower() in names:
            return names[cand.lower()]
    return None


def generate_default_remote_map(activities_obj: Dict[str, Any], devices_obj: Dict[str, Any], remote_name: str,
                                roles: Optional[Dict[str, Dict[str, str]]] = None,
                                only_activities: Optional[List[str]] = None) -> Dict[str, Any]:
    """Generate a remote button map (flat hub_rf format) from the activities' devices.

    Used when there is no stock MapList.json ButtonMap for an activity. With roles
    ({activity_id: {role __type: device_id}}), volume keys go to the Volume role's device,
    channel keys to the ChannelChanging role's device and the rest to the activity's main
    device (PlayGame, PlayMovie, ... Display); otherwise the first device with a matching
    command wins.
    """
    acts = activities_obj.get("activities", [])
    devs = {str(d.get("id")): d for d in devices_obj.get("devices", [])}
    roles = roles or {}

    act_mappings: Dict[str, Any] = {}
    for act in acts:
        aid = str(act.get("id"))
        if only_activities is not None and aid not in only_activities:
            continue
        dev_ids = [str(did) for did in act.get("deviceIds", []) if str(did) in devs]
        act_roles = roles.get(aid, {})
        main_dev = next((act_roles[r] for r in MAIN_ROLE_TYPES if act_roles.get(r) in devs), None)

        buttons: Dict[str, Any] = {}
        for button, candidates in DEFAULT_BUTTON_COMMANDS.items():
            if button in VOLUME_BUTTONS:
                preferred = act_roles.get("VolumeActivityRole")
            elif button in CHANNEL_BUTTONS:
                preferred = act_roles.get("ChannelChangingActivityRole") or main_dev
            else:
                preferred = main_dev
            order = ([preferred] if preferred in devs else []) + [d for d in dev_ids if d != preferred]
            if button in ("NumberPlus", "NumberEnter"):
                # The dash and Enter keys belong to the pad: only on the device the digits went to,
                # none without digits (one pad, one device, as the stock pad)
                order = [buttons[f"Number{i}"]["deviceId"] for i in range(10) if f"Number{i}" in buttons][:1]
            for did in order:
                cmd = _find_command(devs[did], candidates)
                if cmd:
                    buttons[button] = _button_entry(did, cmd)
                    break
        act_mappings[aid] = buttons

    return {"remote": remote_name, "activities": act_mappings, "devices": {}}


def fit_stock_remote_maps(maps: List[Dict[str, Any]], warnings: List[str]) -> List[Dict[str, Any]]:
    """The stock remote maps that get a slot: the first REMOTE_SLOT_MAX, a warning for each other."""
    for extra in maps[REMOTE_SLOT_MAX:]:
        warnings.append(f"{str(extra.get('remote') or 'stock remote').lower()}: only {REMOTE_SLOT_MAX} RF slots "
                        "are imported, map skipped")
    return maps[:REMOTE_SLOT_MAX]


def _import_stock_action(act: Optional[Dict[str, Any]], key_label: str, btype: Optional[str], kind: str,
                         label: str, devs: Dict[str, Any], dev_map: Dict[str, str],
                         act_map: Dict[str, str], warnings: List[str]
                         ) -> Tuple[Optional[Dict[str, Any]], Optional[str], Optional[str]]:
    """Convert a stock ButtonAction / ButtonLongPressAction / ButtonDoublePressAction.
    Returns (entry, cmd_name, drop_reason), where drop_reason is None, 'root_cmd', or 'non_command'."""
    if not isinstance(act, dict) or not act:
        return None, None, None
    atype = act.get("__type")
    if atype == "ButtonActivityAction" and btype in ("HardRemoteButton", "GestureRemoteButton"):
        aid = act_map.get(str(act.get("ActivityId-")))
        if not aid:
            what = "gesture" if btype == "GestureRemoteButton" else "key"
            warnings.append(f"{label}: {what} '{key_label}' starts unknown activity "
                            f"{act.get('ActivityId-')}, skipped")
            return None, None, None
        return {"action": "activity_start", "activityId": aid}, None, None
    if atype != "ButtonCommandAction":
        return None, None, "non_command"
    if kind == "Root":
        return None, None, "root_cmd"
    did = dev_map.get(str(act.get("DeviceId-")), str(act.get("DeviceId-")))
    cmd = _find_command(devs.get(did), [str(act.get("CommandName") or "")])
    if not cmd:
        if btype == "GestureRemoteButton":
            warnings.append(f"{label}: gesture {key_label}: command '{act.get('CommandName')}' not found on device {did}, skipped")
        else:
            warnings.append(f"{label}: command '{act.get('CommandName')}' not found on device {did}, skipped")
        return None, None, None
    return _button_entry(did, cmd), cmd, None


def _import_gesture(b: Dict[str, Any], kind: str, label: str, target: Dict[str, Any], devs: Dict[str, Any],
                    dev_map: Dict[str, str], act_map: Dict[str, str], dropped: Dict[str, int],
                    warnings: List[str]) -> None:
    """One gesture of the stock gesture pad: binds the activity's key of the same name,
    preserving short ButtonAction, ButtonLongPressAction (longPress), and ButtonDoublePressAction (doublePress)."""
    def drop(what: str) -> None:
        dropped[what] = dropped.get(what, 0) + 1

    key = STOCK_GESTURE_KEYS.get(str(b.get("ButtonKey") or "").lower())
    if _int(b.get("ButtonState"), 1) == STOCK_GESTURE_REMOVED:
        return  # cleared on the remote, whatever action it still carries (gesturepad.lua ignores it)
    if kind != "Activity" or not key:
        drop("gestures")  # the stock pad had gestures in activity maps only
        return
    entry: Dict[str, Any] = {}
    short_e, _, s_drop = _import_stock_action(b.get("ButtonAction"), key, "GestureRemoteButton", kind,
                                              label, devs, dev_map, act_map, warnings)
    if s_drop == "non_command":
        drop("non-command gestures")
    elif short_e:
        entry.update(short_e)

    long_e, _, l_drop = _import_stock_action(b.get("ButtonLongPressAction"), key, "GestureRemoteButton", kind,
                                             label, devs, dev_map, act_map, warnings)
    if l_drop == "non_command":
        drop("non-command gestures")
    elif long_e:
        entry["longPress"] = long_e

    dbl_e, _, d_drop = _import_stock_action(b.get("ButtonDoublePressAction"), key, "GestureRemoteButton", kind,
                                            label, devs, dev_map, act_map, warnings)
    if d_drop == "non_command":
        drop("non-command gestures")
    elif dbl_e:
        entry["doublePress"] = dbl_e

    if entry:
        target[key] = entry


def generate_stock_remote_maps(map_list_path: str, devices_obj: Dict[str, Any], dev_map: Dict[str, str],
                               act_map: Dict[str, str], warnings: List[str],
                               start_screens: Optional[Dict[str, str]] = None) -> List[Dict[str, Any]]:
    """Convert the stock MapList.json ButtonMaps into hub_rf remote maps, one per stock remote.

    Activity maps become activities -> id -> button, device maps (device browser) become
    devices -> id -> button, an activity's screen buttons become its screen_buttons list, except
    its number pad buttons (FunctionGroupType 2, commands 0-9, the dash and Enter: see
    STOCK_NUMPAD_KEYS), which bind its keys Number0..Number9, NumberPlus and NumberEnter. A
    remote's Root map (the keys with nothing running) becomes the "-1" entry, and a key that
    starts an activity (a Companion's or Smart Control's activity keys) an activity_start entry.
    Only those keys are kept from a Root map: hub_rf also uses "-1" for any key the running
    activity leaves unmapped, so a Root map's device commands would be sent in every activity.
    A gesture of the stock gesture pad (GestureRemoteButton) binds the activity's key of the same
    name (SwipeUp, SwipeDown, SwipeLeft, SwipeRight, Tap: the remote's gesture screen). hub_rf has
    no long press or double press (also a gesture's hold and double tap), so those are reported and
    dropped.
    An activity the stock remote opened on its favourite channels or number pad (start_screens,
    {new activity id: stock StartScreen}, see STOCK_PAD_START_SCREENS) gets a "startPage":
    "favorites" when its map has favourites, else "numpad" when its digit keys came from its
    number pad buttons.
    Maps are returned with the remote that has screen buttons first.
    """
    with open(map_list_path, "r", encoding="utf-8") as f:
        stock = json.load(f)
    devs = {str(d.get("id")): d for d in devices_obj.get("devices", [])}
    remotes: Dict[str, Dict[str, Any]] = {}

    for bm in stock.get("ButtonMaps") or []:
        if not isinstance(bm, dict):
            continue
        ident = str(bm.get("ButtonMapIdentifier") or "")
        # "<remote model>Activity<id>", "<remote model>Device<id>" or "<remote model>Root". The
        # remotes of one Hub share the RemoteId, so the model (16417 a touchscreen remote, 16422 a
        # Companion, 16414 a Smart Control) is what tells their maps apart.
        m = re.search(r"(\d*)(?:(Activity|Device)(-?\d+)|Root)$", ident)
        if not m:
            continue
        kind = m.group(2) or "Root"
        if kind == "Root":
            ctx = "-1"
        else:
            ctx = (act_map if kind == "Activity" else dev_map).get(m.group(3))
            if not ctx:
                warnings.append(f"button map {ident}: unknown {kind.lower()} {m.group(3)}, skipped")
                continue
        rid = m.group(1) or str(bm.get("RemoteId-") or bm.get("RemoteId") or "0")
        rmap = remotes.setdefault(rid, {"activities": {}, "devices": {}, "_screen": {}})
        target = (rmap["devices"] if kind == "Device" else rmap["activities"]).setdefault(ctx, {})
        label = "root map" if kind == "Root" else f"{kind.lower()} {ctx}"
        dropped: Dict[str, int] = {}
        soft = []
        # (pad key, its entry, the on-screen button it is otherwise), in the map's order
        numpad: List[Tuple[str, Dict[str, Any], Tuple[Tuple[int, int], Dict[str, Any]]]] = []
        root_commands = 0

        for pos, b in enumerate(bm.get("Buttons") or []):
            if not isinstance(b, dict):
                continue
            btype = b.get("__type")
            if btype == "GestureRemoteButton":
                _import_gesture(b, kind, label, target, devs, dev_map, act_map, dropped, warnings)
                continue
            short_raw = b.get("ButtonAction")
            long_raw = b.get("ButtonLongPressAction")
            double_raw = b.get("ButtonDoublePressAction")
            key_label = str(b.get("ButtonKey") or "")
            short_e, cmd, s_drop = _import_stock_action(short_raw, key_label, btype, kind, label, devs, dev_map, act_map, warnings)
            if s_drop == "root_cmd":
                root_commands += 1
                continue
            long_e, _, l_drop = _import_stock_action(long_raw, key_label, btype, kind, label, devs, dev_map, act_map, warnings)
            dbl_e, _, d_drop = _import_stock_action(double_raw, key_label, btype, kind, label, devs, dev_map, act_map, warnings)
            if l_drop == "non_command" or d_drop == "non_command":
                dropped["non-command buttons"] = dropped.get("non-command buttons", 0) + 1
            if (s_drop == "non_command" and not long_e and not dbl_e) or (
                    not short_raw and not long_raw and not double_raw):
                dropped["non-command buttons"] = dropped.get("non-command buttons", 0) + 1
                continue
            if not short_e and not long_e and not dbl_e:
                continue
            entry: Dict[str, Any] = dict(short_e) if short_e else {}
            if long_e:
                entry["longPress"] = long_e
            if dbl_e:
                entry["doublePress"] = dbl_e
            if btype == "HardRemoteButton":
                key = str(b.get("ButtonKey") or "")
                if key.lower() in STOCK_GESTURE_KEYS:
                    # the stock config copies the gestures to the Smart Control's maps as keys it
                    # does not have: only the touchscreen remote's gesture screen sends them
                    dropped["gestures"] = dropped.get("gestures", 0) + 1
                    continue
                hub_key = STOCK_BUTTON_KEY_ALIASES.get(key.lower()) or _HUB_BUTTON_BY_LOWER.get(key.lower())
                if not hub_key:
                    warnings.append(f"{label}: stock key '{key}' has no hub_rf button name, skipped")
                    continue
                target[hub_key] = entry
            elif btype == "SoftRemoteButton":
                if kind != "Activity":
                    continue
                act = short_raw or {}
                group = _int(b.get("FunctionGroupType"), 0)
                pad_key = STOCK_NUMPAD_KEYS.get(str(act.get("CommandName") or "").lower())
                menu = b.get("MenuItem") or {}
                # the position in the map is the last sort key: buttons of one group and index keep
                # the map's order, also one that goes back to the screen after the loop
                fallback_cmd = cmd or (long_e or dbl_e or {}).get("command") or ""
                on_screen = ((group, _int(menu.get("IndexInMenu"), 0), pos),
                             dict(entry, label=str(b.get("TextOnRemote") or fallback_cmd)[:12]))
                if group == STOCK_NUMPAD_GROUP and pad_key:
                    numpad.append((pad_key, entry, on_screen))
                else:
                    soft.append(on_screen)
            else:
                dropped["other buttons"] = dropped.get("other buttons", 0) + 1

        # A number pad button binds its key, not an on-screen button. A hard key of the same name
        # in the map wins (a remote with its own number keys); of two pad buttons for one key the
        # last one wins, as on the stock pad (each match replaces the one before). A button that
        # gets no key stays an on-screen button, so no command is lost.
        pad_keys = 0
        pad_digits = False
        for pad_key, pad_entry, on_screen in reversed(numpad):
            if pad_key in target:
                soft.append(on_screen)
            else:
                target[pad_key] = pad_entry
                pad_keys += 1
                pad_digits = pad_digits or pad_key[-1:].isdigit()
        rmap["_pad_count"] = rmap.get("_pad_count", 0) + pad_keys
        start_screen = str((start_screens or {}).get(ctx) or "").lower() if kind == "Activity" else ""
        if start_screen in STOCK_FAVORITES_START_SCREENS and target.get("favorites"):
            target["startPage"] = "favorites"
        elif start_screen in STOCK_PAD_START_SCREENS and pad_digits:
            target["startPage"] = "numpad"
        if soft:
            soft.sort(key=lambda x: x[0])
            rmap["_screen"][ctx] = [e for _, e in soft]
        if not target and not soft:
            # A map with nothing left to import (empty, or every button skipped above) counts as
            # none: an activity then gets the default keys (_complete_remote_map()), and an
            # empty "-1" would stop hub_rf's fallback to a map's only activity
            del (rmap["devices"] if kind == "Device" else rmap["activities"])[ctx]
        if root_commands:
            warnings.append(f"stock remote {rid}: {root_commands} device command key(s) of its root map not "
                            "imported: hub_rf would send them in every activity that leaves the key unmapped")
        if dropped:
            warnings.append(f"{label}: not supported by hub_rf, dropped: "
                            + ", ".join(f"{n} {k}" for k, n in sorted(dropped.items())))

    maps = []
    for rid, rmap in remotes.items():
        screen = rmap.pop("_screen")
        if screen:
            per_act = max(1, SCREEN_BUTTONS_PER_REMOTE // len(screen))
            for ctx, items in screen.items():
                if len(items) > per_act:
                    warnings.append(f"activity {ctx}: {len(items)} screen buttons, kept the first {per_act} "
                                    f"(config push limit {SCREEN_BUTTONS_PER_REMOTE} per remote)")
                rmap["activities"].setdefault(ctx, {})["screen_buttons"] = items[:per_act]
        # The pad keys came from screen buttons: they count, so that the touchscreen remote keeps
        # slot 1 also when its only screen buttons were the number pad
        rmap["_screen_count"] = sum(len(v) for v in screen.values()) + rmap.pop("_pad_count", 0)
        rmap["remote"] = f"Stock remote {rid}"
        maps.append(rmap)
    maps.sort(key=lambda r: -r["_screen_count"])
    for r in maps:
        r.pop("_screen_count")
    return maps


def _remap_activity_refs_in_binding(binding: Any, id_map: Dict[str, str]) -> None:
    if not isinstance(binding, dict):
        return
    for act_item in [binding, binding.get("short"), binding.get("long"),
                     binding.get("longPress"), binding.get("doublePress")]:
        if isinstance(act_item, dict):
            for tag in ["targetActivity", "activityId"]:
                if tag in act_item and str(act_item[tag]) in id_map:
                    act_item[tag] = id_map[str(act_item[tag])]


def remap_remote_map_activities(map_obj: Dict[str, Any], id_map: Dict[str, str]) -> Dict[str, Any]:
    """Remap activity keys and references in a remote button map (RF or Bluetooth)."""
    if not map_obj or not isinstance(map_obj, dict):
        return map_obj

    acts = map_obj.get("activities", {})
    new_acts = {}
    for old_aid, bdata in acts.items():
        new_aid = id_map.get(str(old_aid), str(old_aid))
        if isinstance(bdata, dict):
            sub_dict = bdata.get("buttons") if "buttons" in bdata and isinstance(bdata.get("buttons"), dict) else bdata
            for btn_key, action in list(sub_dict.items()):
                if isinstance(action, dict):
                    _remap_activity_refs_in_binding(action, id_map)
                elif isinstance(action, list) and btn_key in ("screen_buttons", "favorites"):
                    for sbtn in action:
                        _remap_activity_refs_in_binding(sbtn, id_map)
        new_acts[new_aid] = bdata

    map_obj["activities"] = new_acts
    layers = map_obj.get("layers")
    if isinstance(layers, dict):
        for layer_obj in layers.values():
            if isinstance(layer_obj, dict):
                for action in layer_obj.values():
                    _remap_activity_refs_in_binding(action, id_map)
    return map_obj


def remap_remote_map_devices(map_obj: Any, dev_map: Dict[str, str]) -> Any:
    """Rewrite device ids in a remote button map: the "devices" keys and every deviceId value."""
    if not dev_map or not isinstance(map_obj, dict):
        return map_obj
    out = _remap_device_refs(map_obj, dev_map)
    devs = out.get("devices")
    if isinstance(devs, dict):
        out["devices"] = {dev_map.get(str(k), str(k)): v for k, v in devs.items()}
    return out


def collect_device_refs(obj: Any) -> set:
    """Every device id an object refers to: DEVICE_REF_KEYS values, "deviceIds" lists and the
    keys of a remote map's "devices" object."""
    refs: set = set()
    if isinstance(obj, dict):
        for k, v in obj.items():
            if k in DEVICE_REF_KEYS and isinstance(v, (str, int)) and not isinstance(v, bool):
                refs.add(str(v))
            elif k == "deviceIds" and isinstance(v, list):
                refs.update(str(x) for x in v if isinstance(x, (str, int)) and not isinstance(x, bool))
            elif k == "devices" and isinstance(v, dict):
                refs.update(str(x) for x in v)
            refs |= collect_device_refs(v)
    elif isinstance(obj, list):
        for v in obj:
            refs |= collect_device_refs(v)
    return refs


def shorten_long_device_ids(devices_obj: Optional[Dict[str, Any]], activities_obj: Optional[Dict[str, Any]],
                            warnings: List[str], maps: Optional[List[Any]] = None) -> Dict[str, str]:
    """Give a short id to every device whose id the RF protocol cannot carry, on any import path.

    A harmony-ng config or bundle can hold long ids (an import made before stock ids were
    shortened, or devices added by other tools). Devices whose id already fits keep it; each
    long id gets the lowest free number that no device has and nothing refers to: a reference
    left over from a deleted device (in the activities, the devices or the remote maps given in
    maps) never ends up pointing at a renumbered device, and map keys never collide. Every
    reference follows (activities, power sequences, Bluetooth trigger; the caller remaps the
    remote maps). Returns the old -> new map (empty when every id already fits)."""
    if not devices_obj:
        return {}
    devs = [d for d in devices_obj.get("devices", []) if isinstance(d, dict)]
    used = {str(d.get("id", "")) for d in devs if not rf_id_too_long(d.get("id", ""))}
    used |= collect_device_refs(devices_obj) | collect_device_refs(activities_obj) | collect_device_refs(maps or [])
    dev_map: Dict[str, str] = {}
    next_id = 1
    for d in devs:
        old_id = str(d.get("id", ""))
        if not rf_id_too_long(old_id) or old_id in dev_map:
            continue
        while str(next_id) in used:
            next_id += 1
        dev_map[old_id] = str(next_id)
        used.add(str(next_id))
    if dev_map:
        apply_device_id_map(devices_obj, activities_obj, dev_map)
        warnings.append(f"device ids longer than the {RF_DEVICE_ID_MAX} bytes the RF protocol carries were renumbered: "
                        + ", ".join(f"{o} -> {n}" for o, n in dev_map.items()))
    return dev_map


def _read_config_maps(cfg_dir: Optional[str]) -> List[Any]:
    """The remote maps of a config folder, read only for the device ids they refer to."""
    maps: List[Any] = []
    if not cfg_dir:
        return maps
    for name in SLOT_MAP_FILES + ("elite_remote_map.json", "bt_remote_map.json"):
        path = os.path.join(cfg_dir, name)
        if os.path.isfile(path):
            try:
                with open(path, "r", encoding="utf-8") as f:
                    maps.append(json.load(f))
            except (OSError, ValueError):
                pass  # read again (and reported) when the map itself is migrated
    return maps


def check_step_commands(devices_obj: Dict[str, Any], activities_obj: Optional[Dict[str, Any]],
                        warnings: List[str]) -> None:
    """Warn about power and activity steps whose command doesn't exist on the target device."""
    devs = {str(d.get("id")): d for d in devices_obj.get("devices", [])}

    def check(where: str, did: str, steps: List[Dict[str, Any]]) -> None:
        for st in steps or []:
            if _is_if_step(st):
                check(where, did, st.get("then"))
                check(where, did, st.get("else"))
            if str(st.get("type", "Command")).lower() not in ("command", "ircommand"):
                continue
            target = str(st.get("deviceId") or did)
            if target in devs and not _find_command(devs[target], [str(st.get("command") or "")]):
                warnings.append(f"{where}: step '{st.get('command')}' not found on device '{devs[target].get('name')}'")

    for did, d in devs.items():
        check(f"device '{d.get('name')}' power on", did, d.get("powerOnSequence"))
        check(f"device '{d.get('name')}' power off", did, d.get("powerOffSequence"))
    for a in (activities_obj or {}).get("activities", []):
        check(f"activity '{a.get('name')}' start", "", a.get("startSequence"))
        check(f"activity '{a.get('name')}' stop", "", a.get("stopSequence"))


def pin_duplicate_command_transports(devices_obj: Dict[str, Any], *objs: Any) -> None:
    """On a Combined device two commands may share a name on different transports (stock 65:
    the same command over the network and IR). A step or key that names one of them without a
    transport would send whichever the Hub finds first: give it the device's first transport (IR
    when the device has it, as stock devices without that pair are migrated). Covers the device's
    own power sequences and every {"deviceId", "command"} entry in objs (activities, remote maps)."""
    pins: Dict[str, Tuple[str, set]] = {}
    for d in (devices_obj or {}).get("devices", []):
        trs = d.get("transports")
        if d.get("type") != "Combined" or not isinstance(trs, list) or not trs:
            continue
        seen: Dict[str, set] = {}
        for c in d.get("commands") or []:
            if isinstance(c, dict) and c.get("name"):
                seen.setdefault(str(c["name"]).lower(), set()).add(c.get("transport") or trs[0])
        dups = {n for n, t in seen.items() if len(t) > 1}
        if dups:
            pins[str(d.get("id"))] = (trs[0], dups)
            for st in (d.get("powerOnSequence") or []) + (d.get("powerOffSequence") or []):
                if isinstance(st, dict) and str(st.get("command") or "").lower() in dups:
                    st.setdefault("transport", trs[0])
    if not pins:
        return

    def walk(obj: Any) -> None:
        if isinstance(obj, dict):
            pin = pins.get(str(obj.get("deviceId")))
            if pin and isinstance(obj.get("command"), str) and obj["command"].lower() in pin[1]:
                obj.setdefault("transport", pin[0])
            for v in obj.values():
                walk(v)
        elif isinstance(obj, list):
            for v in obj:
                walk(v)

    for o in objs:
        walk(o)


def _complete_remote_map(map_obj: Dict[str, Any], activities_obj: Dict[str, Any], devices_obj: Dict[str, Any],
                         remote_name: str, roles: Dict[str, Dict[str, str]]) -> Dict[str, Any]:
    """Add default maps for activities the stock MapList has no ButtonMap for."""
    missing = [str(a.get("id")) for a in activities_obj.get("activities", [])
               if str(a.get("id")) not in map_obj.get("activities", {})]
    if missing:
        defaults = generate_default_remote_map(activities_obj, devices_obj, remote_name, roles, missing)
        map_obj.setdefault("activities", {}).update(defaults["activities"])
    map_obj["remote"] = remote_name
    return map_obj


# Device fields of a Combined or plugin device (docs/API.md 3.10) that sanitize_devices_json()
# keeps as they are: the Hub's config_sanitize.c checks them at load
DEVICE_KEPT_FIELDS = ("transports", "http", "tcp", "plugin", "plugins", "config", "stateSource", "stateProbe")
# Command fields kept as they are; on a Combined device every field of a command is kept (its
# transport decides which ones the Hub reads), only IR fields go from a command of another transport
COMMAND_KEPT_FIELDS = ("transport", "commandClass", "macroSteps")
IR_COMMAND_FIELDS = ("port", "repeats")
# Step fields that pick one command of a pair on a Combined device (docs/API.md 3.10)
STEP_KEPT_FIELDS = ("commandId", "transport", "plugin")


def _is_if_step(s: Any) -> bool:
    """A condition with two branches of steps (docs/API.md 4.6c)."""
    return isinstance(s, dict) and str(s.get("type") or "").lower() == "if"


def _is_macro_command(c: Any) -> bool:
    """A device command sequence, as the Hub's device_command_is_macro() (net_device.h) tells it."""
    return isinstance(c, dict) and (str(c.get("transport") or "").lower() == "macro"
                                    or isinstance(c.get("macroSteps"), list))


def sanitize_devices_json(devices_obj: Dict[str, Any]) -> Dict[str, Any]:
    """Normalize devices to canonical v2.0 schema."""
    devs = devices_obj.get("devices") or (devices_obj if isinstance(devices_obj, list) else [])
    clean_devs = []

    for d in devs:
        if not isinstance(d, dict):
            continue
        did = str(d.get("id") or d.get("Id-") or d.get("Id") or "").strip()
        if not did:
            continue
        # Same rule as the Hub's config_sanitize.c: transport 32 marks a Bluetooth device
        transport = d.get("transport")
        transport = transport if isinstance(transport, int) and not isinstance(transport, bool) else None
        dtype = d.get("type") or ("BT" if transport == 32 else "IR")
        is_bt = transport == 32 or str(dtype).lower() in ("bt", "bthid") or "bluetooth" in str(dtype).lower()
        clean_dev = {
            "id": did,
            "name": d.get("name") or d.get("Name") or "Device",
            "type": dtype,
            "manufacturer": d.get("manufacturer") or d.get("Manufacturer") or "",
            "model": d.get("model") or d.get("Model") or "",
            "controlPort": _int(d.get("controlPort"), 7),
            "icon": d.get("icon") or "",
            "interDeviceDelay": _int(d.get("interDeviceDelay"), 500),
            "interKeyDelay": _int(d.get("interKeyDelay"), 100),
            "holdInterKeyDelay": _int(d.get("holdInterKeyDelay"), 200),
            "defaultInterDeviceDelay": _int(d.get("defaultInterDeviceDelay"), 500),
            "powerOnDelay": _int(d.get("powerOnDelay"), 1500),
            "isPowerAlwaysOn": bool(d.get("isPowerAlwaysOn")),
            "bdaddr": d.get("bdaddr") or d.get("btHost") or "",
            "btHost": d.get("bdaddr") or d.get("btHost") or "",
            "btAutoReconnect": _int(d.get("btAutoReconnect"), 1, keep_zero=True),
            "btReconnectDurationSec": _int(d.get("btReconnectDurationSec"), 0),
            "btReconnectDelaySec": _int(d.get("btReconnectDelaySec"), -1, keep_zero=True),
            "btTriggerDeviceId": d.get("btTriggerDeviceId") or "",
            "btTriggerCommandName": d.get("btTriggerCommandName") or "",
            "powerOnSequence": d.get("powerOnSequence") or [],
            "powerOffSequence": d.get("powerOffSequence") or [],
            "commands": []
        }
        if transport is not None:
            clean_dev["transport"] = transport
        combined = str(dtype).lower() == "combined"
        transports = d.get("transports") if isinstance(d.get("transports"), list) else []
        for key in DEVICE_KEPT_FIELDS:
            if d.get(key) is not None:
                clean_dev[key] = d[key]
        press_min = _press_min_repeats(d.get("pressMinRepeats"))
        if press_min is not None:
            clean_dev["pressMinRepeats"] = press_min
        for idx, c in enumerate(d.get("commands", [])):
            # A command is an object, or (older configs) just its name
            if isinstance(c, str):
                cname = c
            elif isinstance(c, dict):
                cname = c.get("name") or ""
            else:
                continue
            if not cname:
                continue
            kcode = convert_hid_code(c.get("keyCode") if isinstance(c, dict) else "")
            raw = convert_hid_code(c.get("raw") if isinstance(c, dict) else "")
            cobj: Dict[str, Any] = {
                "name": cname,
                "id": c.get("id") if isinstance(c, dict) and c.get("id") is not None else idx,
                "keyCode": kcode,
                "raw": raw
            }
            if isinstance(c, dict):
                if combined:
                    cobj = {**c, **cobj}
                for key in COMMAND_KEPT_FIELDS:
                    if c.get(key) is not None:
                        cobj[key] = c[key]
            if _is_macro_command(c):
                for key in IR_COMMAND_FIELDS:
                    cobj.pop(key, None)
            elif combined:
                # a command without a transport goes over the device's first one
                if (cobj.get("transport") or (transports[0] if transports else "ir")) == "ir":
                    cobj["port"] = _int(cobj.get("port"), clean_dev["controlPort"], keep_zero=True)
                else:
                    for key in IR_COMMAND_FIELDS:
                        cobj.pop(key, None)
            elif clean_dev["type"] == "IR" and not is_bt:
                cobj["repeats"] = _int(c.get("repeats"), 3) if isinstance(c, dict) else 3
                cobj["port"] = _int(c.get("port"), clean_dev["controlPort"]) if isinstance(c, dict) else clean_dev["controlPort"]
            if isinstance(c, dict) and c.get("isMacro") is True:
                cobj["isMacro"] = True
            clean_dev["commands"].append(cobj)

        if d.get("mqttEnabled") or clean_dev["type"] == "MQTT":
            clean_dev["mqttEnabled"] = True
            clean_dev["mqttTopic"] = d.get("mqttTopic") or "{base_topic}/button/{device}/{command}"
            clean_dev["mqttPulseMs"] = _int(d.get("mqttPulseMs"), 1000)
        inputs = clean_device_inputs(d.get("inputs"), clean_dev["commands"])
        if inputs:
            clean_dev["inputs"] = inputs

        clean_devs.append(clean_dev)

    return {"devices": clean_devs}


BDADDR_RE = re.compile(r"^[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}$")


def merge_bt_device_hosts(devices_obj: Optional[Dict[str, Any]], bt_obj: Any) -> int:
    """Copy host addresses from a legacy bt-devices.json into devices.json.

    The Hub no longer reads bt-devices.json: devices.json "bdaddr" is the only
    device-to-host mapping. As in hub_daemon's start-up migration (bt_migrate.c), only devices
    without a host get one. Returns the number of devices changed.
    """
    if not devices_obj:
        return 0
    entries = bt_obj if isinstance(bt_obj, list) else (bt_obj.get("devices") if isinstance(bt_obj, dict) else None)
    if not isinstance(entries, list):
        return 0
    by_id = {str(d.get("id")): d for d in devices_obj.get("devices", []) if isinstance(d, dict) and d.get("id") is not None}
    changed = 0
    for e in entries:
        if not isinstance(e, dict) or e.get("id") is None:
            continue
        addr = e.get("bdaddr") or e.get("btHost") or ""
        dev = by_id.get(str(e.get("id")))
        if dev is None or not isinstance(addr, str) or not BDADDR_RE.match(addr) or addr == "00:00:00:00:00:00":
            continue
        if dev.get("bdaddr") or dev.get("btHost"):
            continue
        # sanitize_devices_json() writes both keys with the same value
        dev["bdaddr"] = addr
        dev["btHost"] = addr
        changed += 1
    return changed


def sanitize_activities_json(activities_obj: Dict[str, Any]) -> Tuple[Dict[str, Any], Dict[str, str]]:
    """Ensure activity IDs are short (1, 2, 3...) and sequence steps use canonical delay."""
    acts = activities_obj.get("activities") or (activities_obj if isinstance(activities_obj, list) else [])
    clean_acts = []
    id_map: Dict[str, str] = {}
    next_id = 1

    # Check if shortening is required
    needs_short = False
    for a in acts:
        if not isinstance(a, dict):
            continue
        aid = str(a.get("id", ""))
        if aid and aid != "-1" and (len(aid) > 2 or not aid.isdigit() or int(aid) > 63):
            needs_short = True
            break

    for a in acts:
        if not isinstance(a, dict):
            continue
        old_id = str(a.get("id") or a.get("Id-") or a.get("Id") or "").strip()
        if not old_id or old_id == "0":
            continue

        if old_id == "-1":
            new_id = "-1"
        elif needs_short:
            new_id = str(next_id)
            next_id += 1
        else:
            new_id = old_id

        id_map[old_id] = new_id

        # Normalize startSequence
        start_seq = a.get("startSequence") or a.get("startSteps") or _stock_activity_actions(a.get("EnterActions"))
        norm_start = []
        for idx, s in enumerate(start_seq):
            if _is_if_step(s):  # its branches and condition as they are: the Hub checks them
                norm_start.append(s)
                continue
            cname = s.get("command") or s.get("CommandName") or s.get("Command") or ""
            stype = s.get("type") or s.get("Type") or "Command"
            is_sw = (stype.lower() in ["switched", "activityswitched"] or cname.lower() == "switched")
            is_dl = (stype.lower() == "delay" or s.get("__type") == "DelayActivityAction" or not is_sw and stype.lower() == "delay")
            del_val = s.get("delay")
            if del_val is None:
                del_val = s.get("delay_ms") or s.get("delayMs") or s.get("Delay") or s.get("Duration") or 0
            del_val = int(del_val) if str(del_val).isdigit() else 0
            norm_start.append({
                "id": s.get("id") if s.get("id") is not None else idx,
                "type": "Switched" if is_sw else ("Delay" if is_dl else "Command"),
                "deviceId": str(s.get("deviceId") or s.get("DeviceId-") or s.get("DeviceId") or "0"),
                "command": "Switched" if is_sw else cname,
                "delay": del_val,
                "order": _int(s.get("order"), idx, keep_zero=True),
                **{k: s[k] for k in STEP_KEPT_FIELDS if s.get(k) is not None}
            })

        # Normalize stopSequence
        stop_seq = a.get("stopSequence") or a.get("stopSteps") or _stock_activity_actions(a.get("LeaveActions"))
        norm_stop = []
        for idx, s in enumerate(stop_seq):
            if _is_if_step(s):  # its branches and condition as they are: the Hub checks them
                norm_stop.append(s)
                continue
            cname = s.get("command") or s.get("CommandName") or s.get("Command") or ""
            stype = s.get("type") or s.get("Type") or "Command"
            is_sw = (stype.lower() in ["switched", "activityswitched"] or cname.lower() == "switched")
            is_dl = (stype.lower() == "delay" or s.get("__type") == "DelayActivityAction" or not is_sw and stype.lower() == "delay")
            del_val = s.get("delay")
            if del_val is None:
                del_val = s.get("delay_ms") or s.get("delayMs") or s.get("Delay") or s.get("Duration") or 0
            del_val = int(del_val) if str(del_val).isdigit() else 0
            norm_stop.append({
                "id": s.get("id") if s.get("id") is not None else idx,
                "type": "Switched" if is_sw else ("Delay" if is_dl else "Command"),
                "deviceId": str(s.get("deviceId") or s.get("DeviceId-") or s.get("DeviceId") or "0"),
                "command": "Switched" if is_sw else cname,
                "delay": del_val,
                "order": _int(s.get("order"), idx, keep_zero=True),
                **{k: s[k] for k in STEP_KEPT_FIELDS if s.get(k) is not None}
            })

        clean_acts.append({
            "id": new_id,
            "name": a.get("name") or ("PowerOff" if new_id == "-1" else "Activity"),
            "type": a.get("type") or "Generic",
            "icon": a.get("icon") or resolve_activity_icon(a.get("name") or "", a.get("type") or ""),
            "order": _int(a.get("order"), 0),
            "deviceIds": [str(did) for did in a.get("deviceIds", [])],
            "startSequence": norm_start,
            "stopSequence": norm_stop
        })

    return {"activities": clean_acts}, id_map


# The size of a remote map the Hub reads (payload/source/remote_slots.h REMOTE_MAP_FILE_MAX): hub_rf
# and hub_btstack load a map file below it, and GET /api/rf-mapping answers 500 for a larger one
REMOTE_MAP_FILE_MAX = 256 * 1024


def write_remote_map(path: str, map_obj: Any, warnings: List[str]) -> bool:
    """A remote map file as the Hub's editors save it: compact (indented, a map takes about 1.7
    times the bytes). One the Hub would not read is not written (the rest of the migration goes
    on; the editors build that remote's map again): False, with a warning, also on stderr."""
    text = json.dumps(map_obj, separators=(",", ":"), ensure_ascii=False)
    size = len(text.encode("utf-8"))
    if size >= REMOTE_MAP_FILE_MAX:
        msg = (f"{os.path.basename(path)} not migrated: it would be {size} bytes, the Hub reads remote maps "
               f"below {REMOTE_MAP_FILE_MAX} bytes. That remote has no key map until one is made in the editor")
        warnings.append(msg)
        print(f"[!] {msg}", file=sys.stderr)
        return False
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    return True


def hub_time_zone(name: Any) -> Optional[str]:
    """A time zone name as the Hub knows it ("europe/rome" -> "Europe/Rome"); None when the Hub
    does not know it."""
    if not isinstance(name, str) or not name.strip():
        return None
    key = name.strip().lower()
    if key in TIME_ZONE_ALIASES:
        return TIME_ZONE_ALIASES[key]
    return next((z for z in HUB_TIME_ZONES if z.lower() == key), None)


def stock_time_zone(res_dir: str, warnings: List[str]) -> Optional[str]:
    """The stock Hub's time zone (STOCK_CONTEXT_FILE), as the Hub names it; None when the stock
    files have none, or, with a warning, when the Hub knows none of its names or the file cannot
    be read."""
    path = os.path.join(res_dir, STOCK_CONTEXT_FILE)
    if not os.path.isfile(path):
        return None
    try:
        with open(path, "r", encoding="utf-8") as f:
            locale = json.load(f).get("Locale")
    except (OSError, ValueError, AttributeError) as e:
        warnings.append(f"Time zone not migrated: {STOCK_CONTEXT_FILE} could not be read ({e}); "
                        "set it in the Hub settings")
        return None
    if not isinstance(locale, dict):
        return None
    names = [locale[k] for k in STOCK_TIME_ZONE_KEYS if isinstance(locale.get(k), str) and locale[k].strip()]
    for name in names:
        zone = hub_time_zone(name)
        if zone:
            return zone
    if names:
        warnings.append(f"Time zone not migrated: the Hub does not know the stock time zone "
                        f"{names[0]!r}; set it in the Hub settings")
    return None


def apply_stock_time_zone(settings_path: str, zone: str) -> bool:
    """Put the stock time zone into settings.json when it sets none: a time zone of the Harmony-NG
    configuration being migrated stays. True when it was written."""
    try:
        with open(settings_path, "r", encoding="utf-8") as f:
            settings = json.load(f)
    except (OSError, ValueError):
        return False
    if not isinstance(settings, dict) or settings.get("timezone"):
        return False
    settings["timezone"] = zone
    with open(settings_path, "w", encoding="utf-8") as f:
        json.dump(settings, f, indent=2)
    return True


def migrate_directory(source_root: str, dest_harmony: str) -> Dict[str, Any]:
    """Inspect any directory (or backup) and migrate all configs to canonical v2.0."""
    os.makedirs(os.path.join(dest_harmony, "config"), exist_ok=True)
    stats: Dict[str, Any] = {"devices": 0, "activities": 0, "slot1_map": False, "slot2_map": False, "bt_remote_map": False, "mqtt": False, "settings": False, "warnings": []}
    warnings: List[str] = stats["warnings"]

    # 1. Check for stock Logitech resources
    res_dir = None
    for cand in [
        os.path.join(source_root, "data", "resources"),
        os.path.join(source_root, "resources"),
        source_root
    ]:
        if os.path.isfile(os.path.join(cand, "DeviceList.json")):
            res_dir = cand
            break

    # 2. Check for codex / harmony custom configs
    cfg_dir = None
    for cand in [
        os.path.join(source_root, "data", "harmony"),
        os.path.join(source_root, "data", "codex"),
        os.path.join(source_root, "codex"),
        source_root
    ]:
        if os.path.isfile(os.path.join(cand, "config", "devices.json")) or os.path.isfile(os.path.join(cand, "devices.json")):
            cfg_dir = cand
            break

    devices_obj = None
    activities_obj = None
    id_map: Dict[str, str] = {}

    # Prioritize existing codex/harmony configs if present, else stock import
    if cfg_dir:
        dev_path = os.path.join(cfg_dir, "config", "devices.json")
        if not os.path.isfile(dev_path):
            dev_path = os.path.join(cfg_dir, "devices.json")
        if os.path.isfile(dev_path):
            with open(dev_path, "r", encoding="utf-8") as f:
                devices_obj = sanitize_devices_json(json.load(f))

        act_path = os.path.join(cfg_dir, "config", "activities.json")
        if not os.path.isfile(act_path):
            act_path = os.path.join(cfg_dir, "activities.json")
        if os.path.isfile(act_path):
            with open(act_path, "r", encoding="utf-8") as f:
                activities_obj, id_map = sanitize_activities_json(json.load(f))

    # If devices or activities not found in codex, try stock resources
    devices_from_stock = False
    if (not devices_obj or not devices_obj.get("devices")) and res_dir:
        dev_list = os.path.join(res_dir, "DeviceList.json")
        fn_list = os.path.join(res_dir, "FunctionList.json")
        dropped_cmds: List[Dict[str, Any]] = []
        devices_obj = migrate_stock_devices(dev_list, fn_list, warnings, dropped_cmds)
        devices_from_stock = True
        if dropped_cmds:
            # the stock commands left out, for a recovery by hand (not uploaded to the Hub)
            report = os.path.join(dest_harmony, DROPPED_COMMANDS_FILE)
            os.makedirs(os.path.dirname(report), exist_ok=True)
            with open(report, "w", encoding="utf-8") as f:
                json.dump({"commands": dropped_cmds}, f, indent=2)
            stats["dropped_commands"] = len(dropped_cmds)

    activities_from_stock = False
    act_list = os.path.join(res_dir, "ActivityList.json") if res_dir else ""
    if (not activities_obj or not activities_obj.get("activities")) and res_dir and not os.path.isfile(act_list):
        warnings.append("ActivityList.json not found next to DeviceList.json: no activities migrated")
    elif (not activities_obj or not activities_obj.get("activities")) and res_dir:
        dev_list = os.path.join(res_dir, "DeviceList.json") if devices_from_stock else None
        activities_obj, id_map = migrate_stock_activities(act_list, dev_list, warnings,
                                                          devices_obj if devices_from_stock else None)
        activities_from_stock = True

    # Legacy bt-devices.json: its host addresses go into devices.json. Its ids are the ids of
    # the same config's devices.json, so it is merged before any id is renumbered.
    if cfg_dir and devices_obj and not devices_from_stock:
        for cand_b in [os.path.join(cfg_dir, "bt-devices.json"), os.path.join(cfg_dir, "bt_devices.json")]:
            if os.path.isfile(cand_b):
                try:
                    with open(cand_b, "r", encoding="utf-8") as f:
                        merge_bt_device_hosts(devices_obj, json.load(f))
                except (OSError, ValueError) as e:
                    warnings.append(f"{os.path.basename(cand_b)} not merged: {e}")
                break

    # Stock device ids are 8+ digits; give them short ids like the activities
    dev_map: Dict[str, str] = {}
    if devices_from_stock and devices_obj:
        dev_map = shorten_stock_device_ids(devices_obj, activities_obj)
        check_step_commands(devices_obj, activities_obj, warnings)
    else:
        # A config from an older import can still hold stock ids; its maps follow the new ids
        dev_map = shorten_long_device_ids(devices_obj, activities_obj, warnings, _read_config_maps(cfg_dir))
    cfg_dev_map = {} if devices_from_stock else dev_map

    # Stock remote maps (MapList.json) and activity roles, for a full stock import
    stock_maps: List[Dict[str, Any]] = []
    roles: Dict[str, Dict[str, str]] = {}
    if devices_from_stock and activities_from_stock and devices_obj and activities_obj and res_dir:
        roles = {aid: {rt: dev_map.get(did, did) for rt, did in r.items()}
                 for aid, r in stock_activity_roles(os.path.join(res_dir, "ActivityList.json"), id_map).items()}
        map_list = os.path.join(res_dir, "MapList.json")
        if os.path.isfile(map_list):
            start_screens = stock_activity_start_screens(os.path.join(res_dir, "ActivityList.json"), id_map)
            stock_maps = fit_stock_remote_maps(
                generate_stock_remote_maps(map_list, devices_obj, dev_map, id_map, warnings, start_screens), warnings)

    # Write devices.json and activities.json
    if devices_from_stock and devices_obj:
        pin_duplicate_command_transports(devices_obj, activities_obj)
        # plugin devices the stock config gives no address for (STOCK_IP_PLUGINS): their commands
        # fail until the user sets it, so the summary names them as well as the warnings
        for d in devices_obj.get("devices", []):
            if d.get("plugin") and not d.get("config"):
                stats.setdefault("plugin_without_address", {}).setdefault(d["plugin"], []).append(d.get("name", ""))
    if devices_obj:
        out_path = os.path.join(dest_harmony, "config", "devices.json")
        with open(out_path, "w", encoding="utf-8") as f:
            json.dump(devices_obj, f, indent=2)
        stats["devices"] = len(devices_obj.get("devices", []))

    if activities_obj:
        out_path = os.path.join(dest_harmony, "config", "activities.json")
        with open(out_path, "w", encoding="utf-8") as f:
            json.dump(activities_obj, f, indent=2)
        stats["activities"] = len(activities_obj.get("activities", []))

    # 3. Settings
    settings_written = False
    if cfg_dir:
        for cand_s in [os.path.join(cfg_dir, "config", "settings.json"), os.path.join(cfg_dir, "settings.json")]:
            if os.path.isfile(cand_s):
                shutil.copyfile(cand_s, os.path.join(dest_harmony, "config", "settings.json"))
                settings_written = True
                break
    if not settings_written:
        def_settings = {
            "hub_name": "Harmony Hub",
            "dry_run": 0,
            "bt_auto_reconnect": 1,
            "bt_reconnect_duration_sec": 0,
            "bt_reconnect_delay_sec": -1
        }
        with open(os.path.join(dest_harmony, "config", "settings.json"), "w", encoding="utf-8") as f:
            json.dump(def_settings, f, indent=2)
    stats["settings"] = True
    # The stock time zone: without it the Hub runs on UTC
    zone = stock_time_zone(res_dir, warnings) if res_dir else None
    if zone and apply_stock_time_zone(os.path.join(dest_harmony, "config", "settings.json"), zone):
        stats["timezone"] = zone

    # 4. Remote maps, slots 1 to REMOTE_SLOT_MAX: the config folder's own map (slot 1 also as
    # the old elite_remote_map.json), else the stock remote map of that slot. A fresh stock
    # import also gets a default map for slots 1 and 2 (the stock remote and the Companion).
    for slot in range(1, REMOTE_SLOT_MAX + 1):
        slot_obj = None
        if cfg_dir:
            names = [f"remote_slot{slot}_map.json"] + (["elite_remote_map.json"] if slot == 1 else [])
            for name in names:
                cand = os.path.join(cfg_dir, name)
                if os.path.isfile(cand):
                    with open(cand, "r", encoding="utf-8") as f:
                        slot_obj = json.load(f)
                    break

        product = "Harmony Remote" if slot == 1 else "Harmony Companion"
        if slot_obj:
            if id_map:
                slot_obj = remap_remote_map_activities(slot_obj, id_map)
            slot_obj = remap_remote_map_devices(slot_obj, cfg_dev_map)
        elif len(stock_maps) >= slot:
            slot_obj = _complete_remote_map(stock_maps[slot - 1], activities_obj, devices_obj, product, roles)
        elif activities_obj and devices_obj and (slot == 1 or (slot == 2 and res_dir)):
            slot_obj = generate_default_remote_map(activities_obj, devices_obj, product, roles)

        if slot_obj and devices_from_stock:
            pin_duplicate_command_transports(devices_obj, slot_obj)
        if slot_obj:
            stats[f"slot{slot}_map"] = write_remote_map(os.path.join(dest_harmony, f"remote_slot{slot}_map.json"),
                                                        slot_obj, warnings)

    # 5. Bluetooth Remote Map (Physical Bluetooth HID remote, e.g. Homatics B25)
    if cfg_dir:
        bt_map_path = os.path.join(cfg_dir, "bt_remote_map.json")
        if os.path.isfile(bt_map_path):
            with open(bt_map_path, "r", encoding="utf-8") as f:
                bt_map_obj = json.load(f)
            if id_map:
                bt_map_obj = remap_remote_map_activities(bt_map_obj, id_map)
            bt_map_obj = remap_remote_map_devices(bt_map_obj, cfg_dev_map)
            stats["bt_remote_map"] = write_remote_map(os.path.join(dest_harmony, "bt_remote_map.json"),
                                                      bt_map_obj, warnings)

    # 6. MQTT config
    if cfg_dir:
        for cand_m in [os.path.join(cfg_dir, "mqtt.json"), os.path.join(cfg_dir, "mqtt_config.json")]:
            if os.path.isfile(cand_m):
                _copy_secret(cand_m, os.path.join(dest_harmony, "mqtt.json"))
                stats["mqtt"] = True
                break

    # 7. Network & BT stack keys
    if cfg_dir:
        for cand_net in [os.path.join(cfg_dir, "ethernet.conf"), os.path.join(cfg_dir, "hub_id")]:
            if os.path.isfile(cand_net):
                shutil.copyfile(cand_net, os.path.join(dest_harmony, os.path.basename(cand_net)))
        for cand_k in ["btstack_keys.tlv", "btstack_keys.bin"]:
            kf = os.path.join(cfg_dir, cand_k)
            if os.path.isfile(kf):
                _copy_secret(kf, os.path.join(dest_harmony, cand_k))

    return stats


def migrate_bundle_file(bundle_path: str, dest_harmony: str) -> Dict[str, Any]:
    """Import a JSON backup bundle into canonical v2.0 files."""
    os.makedirs(os.path.join(dest_harmony, "config"), exist_ok=True)
    with open(bundle_path, "r", encoding="utf-8") as f:
        bundle = json.load(f)

    stats: Dict[str, Any] = {"devices": 0, "activities": 0, "slot1_map": False, "slot2_map": False, "bt_remote_map": False,
                             "mqtt": False, "settings": False, "bt_keys": False, "warnings": []}
    warnings: List[str] = stats["warnings"]

    if bundle.get("secrets_left_out"):
        warnings.append("This bundle was downloaded without its passwords and keys: enter them again, or download "
                        "it with them (/export/bundle?secrets=1)")

    dev_obj = None
    dev_data = bundle.get("devices")
    if dev_data:
        dev_obj = sanitize_devices_json(dev_data)
        # An old bundle's "bluetooth" section (bt-devices.json): its hosts go into devices.json
        merge_bt_device_hosts(dev_obj, bundle.get("bluetooth"))

    act_obj = None
    act_data = bundle.get("activities")
    id_map = {}
    if act_data:
        act_obj, id_map = sanitize_activities_json(act_data)

    # A bundle from an older import can still hold stock device ids
    dev_map = shorten_long_device_ids(dev_obj, act_obj, warnings,
                                      [bundle.get(k) for k in [f"remote_slot{n}_map" for n in range(1, REMOTE_SLOT_MAX + 1)]
                                       + ["elite_remote_map", "bt_remote_map"]])

    if dev_obj:
        with open(os.path.join(dest_harmony, "config", "devices.json"), "w", encoding="utf-8") as f:
            json.dump(dev_obj, f, indent=2)
        stats["devices"] = len(dev_obj.get("devices", []))

    if act_obj:
        with open(os.path.join(dest_harmony, "config", "activities.json"), "w", encoding="utf-8") as f:
            json.dump(act_obj, f, indent=2)
        stats["activities"] = len(act_obj.get("activities", []))

    set_data = bundle.get("settings")
    if set_data:
        with open(os.path.join(dest_harmony, "config", "settings.json"), "w", encoding="utf-8") as f:
            json.dump(set_data, f, indent=2)
        stats["settings"] = True

    mqtt_data = bundle.get("mqtt")
    if mqtt_data:
        _write_secret(os.path.join(dest_harmony, "mqtt.json"), json.dumps(mqtt_data, indent=2).encode("utf-8"))
        stats["mqtt"] = True

    # Remote maps: the RF slots (slot 1 also as the old elite_remote_map) and the Bluetooth remote
    rf_maps = [(f"remote_slot{n}_map", "elite_remote_map" if n == 1 else None, f"remote_slot{n}_map.json", f"slot{n}_map")
               for n in range(1, REMOTE_SLOT_MAX + 1)]
    for key, alt, fname, stat in rf_maps + [("bt_remote_map", None, "bt_remote_map.json", "bt_remote_map")]:
        map_data = bundle.get(key) or (bundle.get(alt) if alt else None)
        if not map_data:
            continue
        if id_map:
            map_data = remap_remote_map_activities(map_data, id_map)
        map_data = remap_remote_map_devices(map_data, dev_map)
        stats[stat] = write_remote_map(os.path.join(dest_harmony, fname), map_data, warnings)

    net_data = bundle.get("network")
    if net_data:
        with open(os.path.join(dest_harmony, "ethernet.conf"), "w", encoding="utf-8") as f:
            f.write(net_data if isinstance(net_data, str) else json.dumps(net_data))

    wifi_data = bundle.get("wifi")
    if wifi_data:
        _write_secret(os.path.join(dest_harmony, "wpa_supplicant.conf"),
                      (wifi_data if isinstance(wifi_data, str) else json.dumps(wifi_data)).encode("utf-8"))

    bt_keys = bundle.get("btstack_keys")
    if bt_keys:
        try:
            if not isinstance(bt_keys, str):
                raise ValueError("not a base64 string")
            raw_keys = btstack_tlv_unpad(base64.b64decode("".join(bt_keys.split()), validate=True))
            for name in ("btstack_keys.tlv", "btstack_keys.bin"):
                _write_secret(os.path.join(dest_harmony, name), raw_keys)
            stats["bt_keys"] = True
        except (binascii.Error, ValueError, OSError) as e:
            warnings.append(f"Bluetooth link keys not migrated ({e}): paired Bluetooth devices must be paired again")

    return stats


def migrate(src_path: str, dest_dir: str) -> Dict[str, Any]:
    """Migrate from source file/folder to destination harmony directory."""
    src = pathlib.Path(src_path).resolve()
    dest = pathlib.Path(dest_dir).resolve()
    # The output can hold the Wi-Fi passphrase, MQTT password and Bluetooth link keys
    if not dest.exists():
        dest.mkdir(parents=True, mode=0o700)
    # Migrate into a scratch folder next to dest and move the result in only when the whole
    # migration worked, so a failure never leaves a half-migrated dest
    import tempfile
    work = tempfile.mkdtemp(prefix=".migrate_", dir=str(dest))
    try:
        stats = _migrate_into(src, work)
        for root, _dirs, files in os.walk(work):
            rel = os.path.relpath(root, work)
            target_dir = dest if rel == "." else dest / rel
            target_dir.mkdir(parents=True, exist_ok=True)
            for name in files:
                os.replace(os.path.join(root, name), target_dir / name)
        return stats
    finally:
        shutil.rmtree(work, ignore_errors=True)


def _migrate_into(src: pathlib.Path, dest_dir: str) -> Dict[str, Any]:
    dest = pathlib.Path(dest_dir)
    if src.is_file() and src.name.endswith(".tar.gz"):
        import tempfile
        tmp = tempfile.mkdtemp(prefix="harmony_tar_")
        base = os.path.realpath(tmp)
        # Python before 3.14 extracts without a filter: refuse member names that leave tmp
        # ("../x", or an absolute name after the leading "/" of a Hub archive is removed)
        extract_args = {"filter": "data"} if hasattr(tarfile, "data_filter") else {}
        try:
            with tarfile.open(src, "r:gz") as tar:
                for m in tar.getmembers():
                    if m.isfile() or m.isdir():
                        m.name = m.name.lstrip("/")
                        target = os.path.realpath(os.path.join(base, m.name))
                        if target != base and not target.startswith(base + os.sep):
                            raise ValueError(f"Refusing archive member outside the extraction folder: {m.name}")
                        tar.extract(m, tmp, **extract_args)
            return migrate_directory(tmp, str(dest))
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    elif src.is_file() and src.name.endswith(".json"):
        return migrate_bundle_file(str(src), str(dest))
    elif src.is_dir():
        return migrate_directory(str(src), str(dest))
    else:
        raise ValueError(f"Unsupported source format: {src}")


def main() -> None:
    parser = argparse.ArgumentParser(description="Harmony Hub Configuration Migration Tool")
    parser.add_argument("--src", required=True, help="Source path (directory, tar.gz, or bundle.json)")
    parser.add_argument("--dest", required=True, help="Destination directory (e.g. /data/harmony or local test dir)")
    args = parser.parse_args()

    try:
        stats = migrate(args.src, args.dest)
    except Exception as e:
        # stderr: build/deploy_hub.py reports the tool's stderr when a migration fails
        print(f"[-] Migration failed: {type(e).__name__}: {e}", file=sys.stderr)
        sys.exit(1)

    print(f"[+] Migration complete -> {args.dest}")
    print(f"    Devices: {stats.get('devices')}")
    print(f"    Activities: {stats.get('activities')}")
    print(f"    Settings: {stats.get('settings')}")
    if stats.get("timezone"):
        print(f"    Time zone: {stats['timezone']}")
    for n in range(1, REMOTE_SLOT_MAX + 1):
        print(f"    Remote Slot {n}: {stats.get(f'slot{n}_map', False)}")
    print(f"    Bluetooth Remote Map: {stats.get('bt_remote_map')}")
    print(f"    MQTT: {stats.get('mqtt')}")
    if "bt_keys" in stats:
        print(f"    Bluetooth link keys: {stats.get('bt_keys')}")
    for plugin, names in sorted((stats.get("plugin_without_address") or {}).items()):
        print(f"    {plugin} devices without an address: {len(names)} ({', '.join(names)}), "
              "set it in the plugin settings")
    if stats.get("dropped_commands"):
        print(f"    Stock commands left out: {stats['dropped_commands']}, listed in "
              f"{os.path.join(args.dest, DROPPED_COMMANDS_FILE)}")
    print("    The output can hold the Wi-Fi passphrase, MQTT password and Bluetooth link keys:")
    print("    those files are readable by you only; delete the folder once it is on the Hub.")
    for w in stats.get("warnings") or []:
        print(f"[!] {w}")

if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    main()
