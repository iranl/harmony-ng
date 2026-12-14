"""Drive both first-install paths from the packaged, simulated Linux UI.

Use a dedicated Xvfb display. Require the preview banner on every screen
before advancing, and check that no owner keys or backups were created.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time


def x(*args):
    return subprocess.check_output(["xdotool", *map(str, args)], timeout=25, text=True).strip()


def words(text):
    return re.sub("[^a-z0-9]", "", text.lower())


def walkthrough(binary, output):
    with tempfile.TemporaryDirectory() as home:
        env = {**os.environ, "HOME": home, "XDG_STATE_HOME": home, "XDG_CONFIG_HOME": home,
               "HNG_SIMULATE": "1"}
        env.pop("HNG_DEMO", None)
        app = subprocess.Popen([binary, "--preview"], env=env)
        try:
            win = x("search", "--sync", "--onlyvisible", "--pid", app.pid, "--name", "Harmony-NG").splitlines()[0]
            x("windowsize", win, 904, 760)
            x("windowfocus", win)

            def click(a, b):
                x("mousemove", "--window", win, a, b, "click", "1")

            def expect(name, *needles, timeout=15):
                path = output / (name + ".png")
                until = time.monotonic() + timeout
                while True:
                    time.sleep(.4)
                    assert app.poll() is None, "Setup exited"
                    x("mousemove", "--window", win, 12, 24)
                    subprocess.run(["import", "-window", win, path], check=True, timeout=10)
                    page = subprocess.check_output(
                        ["tesseract", path, "stdout", "--psm", "11"], text=True, timeout=12,
                        stderr=subprocess.DEVNULL, env={**os.environ, "OMP_THREAD_LIMIT": "1"})
                    found = words(page)
                    if "simulatedhub" in found and all(words(text) in found for text in needles):
                        return
                    assert time.monotonic() < until, f"Missing preview or text on {name}: {needles}\n{page}"

            def click_text(name, word):
                path = output / (name + ".png")
                tsv = subprocess.check_output(
                    ["tesseract", path, "stdout", "--psm", "11", "tsv"], text=True, timeout=12,
                    stderr=subprocess.DEVNULL, env={**os.environ, "OMP_THREAD_LIMIT": "1"})
                target = words(word)
                for row in tsv.splitlines()[1:]:
                    cols = row.split("\t")
                    if len(cols) >= 12 and words(cols[11]) == target:
                        left, top, width, height = (int(cols[i]) for i in range(6, 10))
                        click(left + width // 2, top + height // 2)
                        return
                raise AssertionError(f"Word {word!r} not found in {name}.png\n{tsv}")

            expect("start", "Hub or remote", "Check USB connection")
            click(610, 390)
            expect("touchscreen", "Set up a touchscreen")
            click(797, 718)
            expect("conversion", "Convert your Harmony Ultimate", "before backup")
            click(797, 718)
            expect("install", "Install Harmony-NG on your Ultimate", "verify a backup")
            click(797, 718)
            expect("complete", "Harmony Ultimate is ready")
            click(94, 719)
            expect("back", "Hub or remote")
            click(424, 390)
            expect("connected", "right Hub", "Logitech firmware")
            click(800, 718)
            expect("wifi", "Your Hub is on")
            click(800, 718)
            expect("review", "Keep my devices", "Start fresh", "Back up settings", "Check a remote")
            # With no import decision the installer must remain on review.
            click(805, 718)
            expect("blocked", "What would you like to bring over", "Back up settings")
            click_text("blocked", "fresh")
            click(805, 718)
            expect("backup", "Preview backup verified", "Continue installation", "Stop here", timeout=20)
            click_text("backup", "Continue")
            expect("installing", "Installing Harmony-NG")
            expect("matter", "Connect your home", timeout=75)
            click(90, 718)
            expect("plugins", "Add plugins")
            click(90, 718)
            expect("done", "Your Hub runs Harmony-NG", "You can add devices in Plugins", "Check your remotes")
            assert not (Path(home) / ".ssh").exists()
            assert not (Path(home) / "harmony-ng/backups").exists()
            print("Simulated touchscreen and stock Hub UI checks passed")
        finally:
            if app.poll() is None:
                app.terminate()
            app.wait(timeout=12)


if __name__ == "__main__":
    assert os.environ.get("HNG_ISOLATED_DISPLAY") == "1", "Use a dedicated test display"
    target = Path(sys.argv[2])
    target.mkdir(parents=True, exist_ok=True)
    walkthrough(Path(sys.argv[1]).resolve(), target)
