# SPDX-License-Identifier: GPL-3.0-only
"""Check exact pictures in real codecs. Needs an ffmpeg program with x264 and x265.

The program only makes the inputs. Without it this test is skipped, and the
self-generated files of test_media still run.
"""

import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

WIDTH, HEIGHT = 320, 176
COUNT = 300


def picture(value):
    """The same sixteen blocks as fixture.cpp draws."""
    luma = bytearray(b"\x80" * (WIDTH * HEIGHT))
    for bit in range(16):
        level = bytes([235 if value >> bit & 1 else 16]) * 32
        for y in range(32):
            start = (32 + bit // 8 * 64 + y) * WIDTH + 32 + bit % 8 * 32
            luma[start:start + 32] = level
    return bytes(luma) + b"\x80" * (WIDTH * HEIGHT // 2)


CASES = {
    "h264.mp4": ["-c:v", "libx264", "-g", "120", "-bf", "3"],
    "h264-open.mkv": ["-c:v", "libx264", "-g", "60", "-bf", "3", "-x264-params", "open-gop=1"],
    "h264.ts": ["-c:v", "libx264", "-g", "60", "-bf", "3"],
    "hevc-open.mp4": ["-c:v", "libx265", "-pix_fmt", "yuv420p10le",
                      "-x265-params", "keyint=60:min-keyint=60:open-gop=1:bframes=4:log-level=error"],
    "hevc-open.ts": ["-c:v", "libx265", "-x265-params", "keyint=60:min-keyint=60:open-gop=1:bframes=4:log-level=error"],
    "vfr.mkv": ["-vf", "settb=1/1000,setpts='(floor(N/2)*67+mod(N,2)*20+gte(N,150)*1500)/1000/TB'", "-fps_mode",
                "passthrough", "-enc_time_base", "1:1000", "-c:v", "libx264", "-g", "48", "-bf", "3"],
    # Starts one second early. The edit list hides the 30 pictures before zero.
    "trimmed.mp4": ["-c:v", "libx264", "-g", "48", "-bf", "3", "-output_ts_offset", "-1", "-avoid_negative_ts", "disabled"],
}


def main():
    ffmpeg = shutil.which("ffmpeg")
    encoders = subprocess.run([ffmpeg, "-v", "error", "-encoders"], capture_output=True, text=True).stdout if ffmpeg else ""
    if "libx264" not in encoders or "libx265" not in encoders:
        print("No ffmpeg program with x264 and x265")
        sys.exit(77)
    frames = b"".join(map(picture, range(COUNT)))

    def run(case):
        name, options = case
        path = Path(folder) / name
        subprocess.run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pix_fmt", "yuv420p", "-s", f"{WIDTH}x{HEIGHT}",
                        "-r", "30000/1001", "-i", "-", "-preset", "veryfast", *options, str(path)],
                       input=frames, check=True, timeout=120)
        first = 30 if name == "trimmed.mp4" else 0
        result = subprocess.run([sys.argv[1], str(path), str(COUNT - first), str(first)], capture_output=True, text=True, timeout=200)
        return name, result.returncode, result.stderr.strip()

    with tempfile.TemporaryDirectory(prefix="librestory-codecs-") as folder, ThreadPoolExecutor(3) as pool:
        results = list(pool.map(run, CASES.items()))
    for name, status, message in results:
        print(name, "ok" if status == 0 else f"FAILED {status} {message}")
    sys.exit(any(status for _, status, _ in results))


if __name__ == "__main__":
    main()
