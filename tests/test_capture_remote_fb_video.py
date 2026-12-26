#!/usr/bin/env python3
"""tools/capture_remote_fb.py --video: the frame stream of the remote's loop, dropped repeats, the
constant frame rate of the recording, the ffmpeg command, and the option checks (no remote, no
ffmpeg run)."""
import io
import pathlib
import subprocess
import sys
import unittest
from unittest import mock

REPO_DIR = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_DIR / "tools"))

import capture_remote_fb as fb  # noqa: E402


def page(value):
    return bytes([value]) * fb.PAGE_BYTES


def frame(value, y=0):
    return f"F{y:<15}".encode() + page(value)


class TrickleStream(io.BytesIO):
    """A pipe: reads return at most 4096 bytes"""

    def read(self, size=-1):
        return super().read(min(size, 4096) if size and size > 0 else 4096)


class VideoTests(unittest.TestCase):
    def test_frames_are_read_from_a_pipe_until_it_ends(self):
        stream = TrickleStream(frame(1) + frame(2, 320) + frame(3)[:100])
        clock = iter([1.0, 2.0, 3.0])
        got = list(fb.read_frames(stream, lambda: next(clock)))
        self.assertEqual(got, [(1.0, page(1)), (2.0, page(2))])

    def test_a_stream_out_of_step_stops(self):
        with self.assertRaises(RuntimeError):
            list(fb.read_frames(io.BytesIO(b"X" * fb.FRAME_HEADER + page(0))))

    def test_repeats_are_dropped_and_the_duration_ends_the_recording(self):
        frames = [(10.0, page(1)), (10.2, page(1)), (10.5, page(2)), (11.0, page(2)), (12.5, page(3))]
        spool = fb.FrameSpool()
        try:
            times, length = fb.record(iter(frames), 2.0, spool)
            self.assertEqual(times, [0.0, 0.5])
            self.assertEqual(length, 2.5)
            self.assertEqual(spool.count, 2)
            self.assertEqual(spool.get(1), page(2))
        finally:
            spool.close()

    def test_ctrl_c_keeps_what_was_recorded(self):
        def frames():
            yield 0.0, page(1)
            yield 0.4, page(2)
            raise KeyboardInterrupt

        spool = fb.FrameSpool()
        try:
            with mock.patch("builtins.print"):
                times, length = fb.record(frames(), 10.0, spool)
            self.assertEqual((times, length, spool.count), ([0.0, 0.4], 0.4, 2))
        finally:
            spool.close()

    def test_a_stream_out_of_step_keeps_what_was_recorded(self):
        stream = io.BytesIO(b"F" + bytes(fb.FRAME_HEADER - 1) + page(1) + b"x" * fb.FRAME_HEADER)
        spool = fb.FrameSpool()
        try:
            with mock.patch("builtins.print") as said:
                times, _ = fb.record(fb.read_frames(stream), 10.0, spool)
            self.assertEqual((times, spool.count), ([0.0], 1))
            self.assertIn("out of step", said.call_args.args[0])
        finally:
            spool.close()

    def test_each_frame_is_shown_as_long_as_it_was_on_the_screen(self):
        self.assertEqual(fb.constant_rate([0.0, 0.5, 1.2], 2.0, 10),
                         [0] * 5 + [1] * 7 + [2] * 8)
        self.assertEqual(fb.constant_rate([0.0], 0.0, 15), [0])

    def test_ffmpeg_reads_raw_pages_and_scales_without_smoothing(self):
        gif = fb.ffmpeg_command("demo.gif", 15, 2)
        self.assertEqual(gif[gif.index("-pixel_format") + 1], "rgb565le")
        self.assertEqual(gif[gif.index("-video_size") + 1], "240x320")
        self.assertEqual(gif[gif.index("-framerate") + 1], "15")
        self.assertIn("scale=iw*2:ih*2:flags=neighbor", gif[gif.index("-vf") + 1])
        self.assertIn("palettegen", gif[gif.index("-vf") + 1])
        self.assertEqual(gif[-1], "demo.gif")
        mp4 = fb.ffmpeg_command("demo.MP4", 30, 1)
        self.assertEqual(mp4[mp4.index("-pix_fmt") + 1], "yuv420p")
        self.assertEqual(mp4[mp4.index("-c:v") + 1], "libx264")

    def test_the_remote_loop_reads_the_visible_page(self):
        self.assertIn(f"bs={fb.ROW_BYTES} skip=$y count={fb.FB_HEIGHT}", fb.VIDEO_LOOP)
        self.assertIn("/sys/class/graphics/fb0/pan", fb.VIDEO_LOOP)

    def run_tool(self, *args):
        return subprocess.run([sys.executable, str(REPO_DIR / "tools" / "capture_remote_fb.py"), *args],
                              capture_output=True, text=True, timeout=30)

    def test_options_are_checked_before_anything_runs(self):
        res = self.run_tool("--video", "demo.webm")
        self.assertNotEqual(res.returncode, 0)
        self.assertIn(".gif or .mp4", res.stderr)
        res = self.run_tool("--video", "demo.gif", "--fps", "0")
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("--fps", res.stderr)

    def test_missing_ffmpeg_is_named(self):
        with mock.patch.object(fb.shutil, "which", return_value=None), \
                mock.patch.object(fb.ssh_hostkeys, "require_known_hosts"), \
                mock.patch.object(sys, "argv", ["capture_remote_fb.py", "--video", "demo.gif"]), \
                mock.patch.object(fb, "capture_video") as capture:
            with self.assertRaises(SystemExit) as stop:
                fb.main()
        self.assertIn("ffmpeg", str(stop.exception.code))
        capture.assert_not_called()


if __name__ == "__main__":
    unittest.main()
