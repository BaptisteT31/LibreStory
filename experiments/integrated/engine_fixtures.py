# SPDX-License-Identifier: GPL-3.0-only
"""Prepare indexed AV inputs and MLT headers for the persistent engine trial.

Headers come from the MLT archive already pinned in experiments/msys2.lock.json.
Nothing is downloaded.
"""
import hashlib
import json
from pathlib import Path
import subprocess as sp
import tarfile

import numpy as np

root = Path(__file__).resolve().parents[2]
out = root / "build" / "integrated"
deps = root / "build" / "deps"
FRAMES, W, H = 900, 1280, 720


def headers():
    lock = json.loads((root / "experiments" / "msys2.lock.json").read_text())
    name, = (n for n in lock if n.startswith("mingw-w64-ucrt-x86_64-mlt-"))
    archive = deps / name
    with archive.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != lock[name]:
            raise ValueError("MLT archive does not match the lock file")
    with tarfile.open(archive) as package:
        for member in package.getmembers():
            if member.isfile() and member.name.startswith("ucrt64/include/"):
                package.extract(member, deps / "mlt-dev", filter="data")
    print("headers", sum(1 for _ in (deps / "mlt-dev").rglob("*.h")))


def picture(n):
    """Ten large luminance blocks carry the frame number. The rest moves."""
    y = np.empty((H, W), dtype=np.uint8)
    y[:] = 60 + (np.arange(W) // 4 + 3 * n) % 120
    for bit in range(10):
        y[:160, bit * 128:(bit + 1) * 128] = 40 if not n >> bit & 1 else 210
    return y.tobytes() + bytes([110]) * (W * H // 4) + bytes([150]) * (W * H // 4)


def encode(name, *options, audio=True):
    dest = out / name
    if dest.exists():
        return
    temp = dest.with_name(dest.stem + ".part" + dest.suffix)
    sound = ["-f", "s16le", "-ar", "48000", "-ac", "2", "-i", str(out / "index.s16")] if audio else []
    proc = sp.Popen(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "yuv420p", "-s", f"{W}x{H}",
                     "-r", "30", "-i", "pipe:0", *sound, "-c:v", "libx264", "-preset", "veryfast", "-crf", "16",
                     "-g", "60", "-bf", "3", *options, str(temp)], stdin=sp.PIPE)
    for n in range(FRAMES):
        proc.stdin.write(picture(n))
    proc.stdin.close()
    if proc.wait():
        raise RuntimeError(f"Encoding {name} failed")
    temp.replace(dest)


if __name__ == "__main__":
    headers()
    noise = np.random.default_rng(5).integers(-6000, 6001, (FRAMES * 1600, 2), dtype=np.int16)
    noise.tofile(out / "index.s16")
    encode("INDEX.mov", "-c:a", "pcm_s16le", "-video_track_timescale", "30000")
    # Video only. Alternating 20 and 47 ms durations, then a 1.5 s hold.
    clock = "settb=1/1000,setpts='(floor(N/2)*67+mod(N,2)*20+gte(N,450)*1500)/1000/TB'"
    encode("INDEXVFR.mkv", "-vf", clock, "-fps_mode", "passthrough", "-enc_time_base", "1:1000", audio=False)
    print("fixtures ready")
