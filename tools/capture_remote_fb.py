#!/usr/bin/env python3
"""
Capture framebuffer screenshots from connected Harmony Elite/Touchscreen remote over SSH.
Dumps /dev/fb0, resolves active panning page (yoffset), converts RGB565 to PNG.
Supports 1x (240x320) and crisp 2x (480x640) scaling for documentation and README.
Zero external dependencies required (uses standard library zlib for PNG encoding).

--video out.gif (or .mp4) records the screen instead, for demos: one SSH session sends the
visible page again and again (from the pan offset, so a page flip is followed), frames that did
not change are dropped, and ffmpeg (which must be installed) makes the GIF or MP4 at --fps,
with each frame shown for as long as it was on the screen. Ctrl+C ends a recording early.
"""

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

# Shared SSH host key policy (tools/ssh_hostkeys.py, next to this file)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ssh_hostkeys  # noqa: E402

DEFAULT_REMOTE_IP = "192.168.2.1"
FB_WIDTH = 240
FB_HEIGHT = 320
PAGE_BYTES = FB_WIDTH * FB_HEIGHT * 2  # 153,600 bytes per 240x320 RGB565 page
ROW_BYTES = FB_WIDTH * 2
# A recorded frame on the wire: "F" and the page's yoffset, padded to 16 bytes, then the page
FRAME_HEADER = 16
VIDEO_FORMATS = (".gif", ".mp4")

# Runs on the remote (BusyBox sh) for --video: the visible page, read from the current pan
# offset (rows of ROW_BYTES), as fast as the remote can send it
VIDEO_LOOP = (
    "while :; do "
    "p=$(cat /sys/class/graphics/fb0/pan 2>/dev/null || echo 0,0); y=${p#*,}; "
    "printf 'F%-15s' \"$y\" && "
    f"dd if=/dev/fb0 bs={ROW_BYTES} skip=$y count={FB_HEIGHT} 2>/dev/null || exit 1; "
    "done"
)


def write_png_rgb(width, height, rgb_bytes, output_path):
    """Write RGB888 byte array to PNG without PIL dependency."""
    # Each scanline in PNG has a filter byte (0x00 = None) followed by RGB triplets
    raw_scanlines = bytearray()
    row_bytes = width * 3
    for y in range(height):
        raw_scanlines.append(0)  # filter type 0
        raw_scanlines.extend(rgb_bytes[y * row_bytes : (y + 1) * row_bytes])

    compressed_idat = zlib.compress(bytes(raw_scanlines), level=9)

    def png_chunk(chunk_type, data):
        c_len = struct.pack(">I", len(data))
        c_crc = struct.pack(">I", zlib.crc32(chunk_type + data) & 0xFFFFFFFF)
        return c_len + chunk_type + data + c_crc

    header = b"\x89PNG\r\n\x1a\n"
    # IHDR: width (4B), height (4B), bit_depth=8 (1B), color_type=2 (RGB) (1B), compression=0, filter=0, interlace=0
    ihdr_data = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    ihdr = png_chunk(b"IHDR", ihdr_data)
    idat = png_chunk(b"IDAT", compressed_idat)
    iend = png_chunk(b"IEND", b"")

    with open(output_path, "wb") as f:
        f.write(header + ihdr + idat + iend)


def rgb565_to_rgb888(raw_565, width=FB_WIDTH, height=FB_HEIGHT, scale=1):
    """Convert RGB565 little-endian raw bytes to RGB888 bytearray with optional integer scaling."""
    out_w = width * scale
    out_h = height * scale
    rgb888 = bytearray(out_w * out_h * 3)

    pixels = struct.unpack(f"<{width * height}H", raw_565[: width * height * 2])

    for y in range(height):
        for x in range(width):
            p = pixels[y * width + x]
            r = ((p >> 11) & 0x1F) * 255 // 31
            g = ((p >> 5) & 0x3F) * 255 // 63
            b = (p & 0x1F) * 255 // 31

            if scale == 1:
                idx = (y * width + x) * 3
                rgb888[idx] = r
                rgb888[idx + 1] = g
                rgb888[idx + 2] = b
            else:
                for dy in range(scale):
                    for dx in range(scale):
                        idx = (((y * scale + dy) * out_w) + (x * scale + dx)) * 3
                        rgb888[idx] = r
                        rgb888[idx + 1] = g
                        rgb888[idx + 2] = b

    return out_w, out_h, bytes(rgb888)


def get_remote_pan(host):
    """Query current framebuffer pan yoffset from sysfs."""
    cmd = [
        "ssh", "-o", "BatchMode=yes", *ssh_hostkeys.ssh_options(host), "-o", "LogLevel=ERROR",
        "-o", "ConnectTimeout=5", f"root@{host}",
        "cat /sys/class/graphics/fb0/pan 2>/dev/null || echo 0,0"
    ]
    try:
        res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
        if res.returncode == 0:
            pan_str = res.stdout.decode().strip()
            parts = pan_str.split(",")
            if len(parts) >= 2:
                return int(parts[0]), int(parts[1])
    except Exception:
        pass
    return 0, 0


def capture_framebuffer(host):
    """Fetch raw /dev/fb0 bytes over SSH."""
    cmd = [
        "ssh", "-o", "BatchMode=yes", *ssh_hostkeys.ssh_options(host), "-o", "LogLevel=ERROR",
        "-o", "ConnectTimeout=5", f"root@{host}",
        "cat /dev/fb0"
    ]
    res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20)
    if res.returncode != 0:
        if ssh_hostkeys.report_failure(res.stderr, host):
            sys.exit(1)
        raise RuntimeError(f"SSH failed ({res.returncode}): {res.stderr.decode('utf-8', errors='replace').strip()}")
    return res.stdout


def read_exact(stream, size):
    """size bytes from stream, or None when it ends first"""
    buf = bytearray()
    while len(buf) < size:
        chunk = stream.read(size - len(buf))
        if not chunk:
            return None
        buf.extend(chunk)
    return bytes(buf)


def read_frames(stream, clock=time.monotonic):
    """(arrival time, page) of each frame of the VIDEO_LOOP stream, until it ends"""
    while True:
        head = read_exact(stream, FRAME_HEADER)
        if head is None:
            return
        if not head.startswith(b"F"):
            raise RuntimeError("the framebuffer stream is out of step (unexpected output on the remote)")
        page = read_exact(stream, PAGE_BYTES)
        if page is None:
            return
        yield clock(), page


class FrameSpool:
    """The distinct frames of a recording, in a temporary file (a minute is easily 100 MB)"""

    def __init__(self):
        self.file = tempfile.TemporaryFile()
        self.count = 0

    def append(self, page):
        self.file.seek(self.count * PAGE_BYTES)
        self.file.write(page)
        self.count += 1

    def get(self, index):
        self.file.seek(index * PAGE_BYTES)
        return self.file.read(PAGE_BYTES)

    def close(self):
        self.file.close()


def record(frames, duration, spool):
    """Keeps the frames that differ from the one before, until duration seconds have passed or the
    frames end (Ctrl+C included). Returns the start time of each kept frame and the length, from
    the first frame, in seconds."""
    times, last, start, now = [], None, None, None
    try:
        for now, page in frames:
            if start is None:
                start = now
            if now - start >= duration:
                break
            if page != last:
                spool.append(page)
                times.append(now - start)
                last = page
    except KeyboardInterrupt:
        print("\n[*] Recording stopped")
    except RuntimeError as exc:
        # An out-of-step stream ends the recording; what was kept so far is still written.
        print(f"\n[!] Recording stopped: {exc}")
    return times, (now - start) if start is not None else 0.0


def constant_rate(times, length, fps):
    """The kept frame each output frame at fps shows: the last one started by then"""
    out, j = [], 0
    for k in range(max(1, round(length * fps))):
        t = k / fps
        while j + 1 < len(times) and times[j + 1] <= t:
            j += 1
        out.append(j)
    return out


def ffmpeg_command(output, fps, scale):
    """ffmpeg reading raw RGB565 pages at fps from stdin and writing output (.gif or .mp4)"""
    size = f"scale=iw*{scale}:ih*{scale}:flags=neighbor"
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pixel_format", "rgb565le",
           "-video_size", f"{FB_WIDTH}x{FB_HEIGHT}", "-framerate", str(fps), "-i", "-"]
    if output.lower().endswith(".gif"):
        return cmd + ["-vf", f"{size},split[a][b];[a]palettegen=stats_mode=diff[p];[b][p]paletteuse=dither=none",
                      "-loop", "0", output]
    return cmd + ["-vf", size, "-c:v", "libx264", "-crf", "18", "-pix_fmt", "yuv420p", "-movflags", "+faststart",
                  output]


def capture_video(host, output, fps, duration, scale):
    cmd = [
        "ssh", "-o", "BatchMode=yes", *ssh_hostkeys.ssh_options(host), "-o", "LogLevel=ERROR",
        "-o", "ConnectTimeout=5", f"root@{host}", VIDEO_LOOP
    ]
    spool = FrameSpool()
    print(f"[*] Recording root@{host} for up to {duration:g} s (Ctrl+C to stop sooner)...")
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        times, length = record(read_frames(proc.stdout), duration, spool)
    finally:
        proc.kill()
        _, err = proc.communicate()
    if not times:
        spool.close()
        if ssh_hostkeys.report_failure(err, host):
            sys.exit(1)
        sys.exit(f"[-] No frame received: {err.decode('utf-8', errors='replace').strip() or 'the stream ended'}")
    order = constant_rate(times, length, fps)
    print(f"[*] {spool.count} distinct frames in {length:.1f} s; writing {len(order)} frames at {fps} fps")
    out_dir = os.path.dirname(output)
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    enc = subprocess.Popen(ffmpeg_command(output, fps, scale), stdin=subprocess.PIPE)
    try:
        for index in order:
            enc.stdin.write(spool.get(index))
        enc.stdin.close()
    except BrokenPipeError:
        pass
    finally:
        spool.close()
    if enc.wait() != 0:
        sys.exit(f"[-] ffmpeg failed ({enc.returncode})")
    print(f"[+] Saved {FB_WIDTH * scale}x{FB_HEIGHT * scale} recording to: {output}")


def main():
    parser = argparse.ArgumentParser(description="Capture screenshot from Harmony Elite remote framebuffer.")
    parser.add_argument("--remote", default=DEFAULT_REMOTE_IP, help=f"Remote IP (default: {DEFAULT_REMOTE_IP})")
    parser.add_argument("--output", "-o", default="screenshot.png", help="Output PNG path (default: screenshot.png)")
    parser.add_argument("--scale", "-s", type=int, default=2, choices=[1, 2, 3, 4], help="Image scaling factor (default: 2)")
    parser.add_argument("--page", "-p", type=int, default=-1, help="Force specific page index 0..2 (-1 for auto pan)")
    parser.add_argument("--video", metavar="OUT", help="Record a GIF or MP4 (.gif, .mp4) instead of a screenshot; needs ffmpeg")
    parser.add_argument("--fps", type=int, default=15, help="Frames per second of the recording (default: 15)")
    parser.add_argument("--duration", "-d", type=float, default=10.0,
                        help="Longest recording in seconds (default: 10; Ctrl+C stops sooner)")
    ssh_hostkeys.add_reset_option(parser, "the remote", DEFAULT_REMOTE_IP)
    args = parser.parse_args()
    if args.video and not args.video.lower().endswith(VIDEO_FORMATS):
        parser.error("--video needs a .gif or .mp4 file name")
    if args.video and (not 1 <= args.fps <= 60 or args.duration <= 0):
        parser.error("--fps takes 1 to 60 and --duration a positive number of seconds")
    ssh_hostkeys.require_known_hosts()
    if args.reset_host_key:
        ssh_hostkeys.reset_host(args.remote)

    if args.video:
        if not shutil.which("ffmpeg"):
            sys.exit("[-] --video needs ffmpeg on this computer (https://ffmpeg.org/download.html)")
        capture_video(args.remote, args.video, args.fps, args.duration, args.scale)
        return

    print(f"[*] Querying framebuffer pan info from root@{args.remote}...")
    xoff, yoff = get_remote_pan(args.remote)
    print(f"[*] Current framebuffer pan: x={xoff}, y={yoff}")

    print(f"[*] Capturing /dev/fb0 stream...")
    fb_bytes = capture_framebuffer(args.remote)
    total_len = len(fb_bytes)
    print(f"[*] Received {total_len} bytes from /dev/fb0 ({total_len // PAGE_BYTES} pages)")

    if total_len < PAGE_BYTES:
        print(f"[-] Error: Incomplete framebuffer read ({total_len} < {PAGE_BYTES} bytes)")
        sys.exit(1)

    if args.page >= 0:
        page_offset = args.page * PAGE_BYTES
    else:
        page_offset = yoff * FB_WIDTH * 2

    if page_offset + PAGE_BYTES > total_len:
        print(f"[!] Warning: Pan offset {page_offset} exceeds total length {total_len}, defaulting to page 0")
        page_offset = 0

    page_bytes = fb_bytes[page_offset : page_offset + PAGE_BYTES]
    w, h, rgb = rgb565_to_rgb888(page_bytes, FB_WIDTH, FB_HEIGHT, scale=args.scale)

    out_dir = os.path.dirname(args.output)
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)

    write_png_rgb(w, h, rgb, args.output)
    print(f"[+] Saved {w}x{h} screenshot to: {args.output}")


if __name__ == "__main__":
    if sys.version_info < (3, 13):
        sys.exit(f"This tool needs Python 3.13 or newer (this is Python {sys.version.split()[0]}).")
    main()
