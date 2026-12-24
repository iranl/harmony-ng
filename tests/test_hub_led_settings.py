#!/usr/bin/env python3
"""The front light's night window in /api/settings (docs/HUB_LED.md, hub_led_night.c).

- GET: led_night_enabled false, 22:00 to 07:00, led_night_now false by default;
- POST: a time that is not HH:MM, and an enabled window that starts and ends at the same time,
  get 400 and nothing is saved;
- POST of a window around the current time (UTC): saved in settings.json, and led_night_now
  turns true at once; turned off again, it is false.

- the light (a plain file, hub_harness.py LED_DIR) and the steady file follow the settings, and the
  window starts by itself (hub_led_tick in the main loop: this waits for the next minute).

The daemon runs on a private mock root with --dry-run.
"""

import json
import os
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hub_harness import HubHarness, LED_DIR, build_mock_lib  # noqa: E402

PORT = 9873


def hhmm(minutes):
    minutes %= 24 * 60
    return "%02d:%02d" % (minutes // 60, minutes % 60)


def light(name="led"):
    try:
        with open(os.path.join(LED_DIR, name)) as f:
            return f.readline().strip()
    except OSError:
        return None


def main():
    failures = []

    def check(cond, name, detail=""):
        print("  %s %s%s" % ("PASS" if cond else "FAIL", name, "" if cond or not detail else ": " + str(detail)))
        if not cond:
            failures.append(name)

    build_mock_lib()
    shutil.rmtree(LED_DIR, ignore_errors=True)
    os.makedirs(LED_DIR)
    with open(os.path.join(LED_DIR, "led"), "w") as f:
        f.write("12\n")
    with HubHarness(port=PORT) as hub:
        settings_file = os.path.join(hub.data_dir, "config", "settings.json")

        st, r = hub.http_get("/api/settings")
        check(st == 200 and r.get("led_night_enabled") is False and r.get("led_night_start") == "22:00"
              and r.get("led_night_end") == "07:00" and r.get("led_night_now") is False,
              "defaults: off, 22:00 to 07:00", r)

        for bad in ("7:00", "24:00", "12:60", "noon", 700):
            st, r = hub.http_post("/api/settings", {"led_night_start": bad})
            check(st == 400 and "HH:MM" in str(r), "start %r refused" % (bad,), (st, r))
        st, r = hub.http_post("/api/settings", {"led_night_enabled": True, "led_night_start": "06:00", "led_night_end": "06:00"})
        check(st == 400 and "same time" in str(r), "start == end refused when enabled", (st, r))
        st, r = hub.http_get("/api/settings")
        check(r.get("led_night_enabled") is False and r.get("led_night_start") == "22:00", "nothing saved by a refusal", r)

        now = time.gmtime()
        m = now.tm_hour * 60 + now.tm_min
        start, end = hhmm(m - 60), hhmm(m + 60)
        st, r = hub.http_post("/api/settings", {"timezone": "UTC", "led_night_enabled": True,
                                                "led_night_start": start, "led_night_end": end})
        check(st == 200 and r.get("led_night_enabled") is True and r.get("led_night_start") == start
              and r.get("led_night_end") == end and r.get("led_night_now") is True,
              "a window around now: saved, led_night_now true", r)
        check((light(), light("steady")) == ("0", "0"), "the light is off, and so is the steady file", (light(), light("steady")))
        with open(settings_file) as f:
            saved = json.load(f)
        check(saved.get("led_night_enabled") is True and saved.get("led_night_start") == start and saved.get("led_night_end") == end,
              "settings.json holds the window", saved)

        st, r = hub.http_post("/api/settings", {"led_night_enabled": False})
        check(st == 200 and r.get("led_night_now") is False and r.get("led_night_start") == start,
              "turned off: led_night_now false, the times kept", r)
        check((light(), light("steady")) == ("4", "4"), "the light is green again", (light(), light("steady")))

        # a window that does not hold now
        st, r = hub.http_post("/api/settings", {"led_night_enabled": True, "led_night_start": hhmm(m + 120),
                                                "led_night_end": hhmm(m + 180)})
        check(st == 200 and r.get("led_night_now") is False, "a window later today: led_night_now false", r)

        # the time zone and the window in one save: the window is in the new zone (Tokyo, UTC+9)
        st, r = hub.http_post("/api/settings", {"timezone": "Asia/Tokyo", "led_night_start": start, "led_night_end": end})
        check(st == 200 and r.get("led_night_now") is False, "a new time zone with a window that is now in the old one", r)
        st, r = hub.http_post("/api/settings", {"timezone": "UTC"})
        check(st == 200 and r.get("led_night_now") is True, "back in the old zone: led_night_now true", r)

        # the window starts by itself, at the next minute (a minute with 5 s left at least)
        if time.gmtime().tm_sec > 55:
            time.sleep(6)
        now = time.gmtime()
        m = now.tm_hour * 60 + now.tm_min
        hub.http_post("/api/settings", {"led_night_start": hhmm(m + 1), "led_night_end": hhmm(m + 60)})
        check(light() == "4", "before the window: green", light())
        deadline = time.time() + 60 - now.tm_sec + 25
        while time.time() < deadline and light() != "0":
            time.sleep(0.5)
        check((light(), light("steady")) == ("0", "0"), "the window started by itself: the light is off", (light(), light("steady")))
    shutil.rmtree(LED_DIR, ignore_errors=True)

    print("%s: %d failure(s)" % ("FAIL" if failures else "OK", len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
