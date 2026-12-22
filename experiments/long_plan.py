# SPDX-License-Identifier: GPL-3.0-only
"""Render and independently verify 10,000 single-frame edits via libav APIs."""
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time

import numpy as np

sys.path.insert(0, str(Path("build/deps/python").resolve()))
import av

ROOT = Path("build/media")
RATE = 25
SAMPLES = 48000 // RATE
CUTS = 10000


def render(plan, target):
    # This bounded fixture has 100 intra frames. Keep one cache shared by all cuts.
    with av.open(str(ROOT / "source.avi")) as src:
        images = [f.to_ndarray(format="gray") for f in src.decode(video=0)]
    with av.open(str(ROOT / "source.avi")) as src:
        samples = np.concatenate([f.to_ndarray().reshape(-1, 2) for f in src.decode(audio=0)])
    assert len(images) == 100 and samples.shape == (100*SAMPLES, 2)
    with av.open(str(target), "w") as out:
        video = out.add_stream("ffv1", rate=RATE)
        video.cctx.width, video.cctx.height, video.cctx.pix_fmt = 640, 360, "gray"
        audio = out.add_stream("pcm_s16le", rate=48000)
        audio.cctx.layout = "stereo"
        for tick, index in enumerate(plan):
            frame = av.VideoFrame.from_ndarray(images[index], format="gray")
            frame.time_base = Fraction(1, RATE)
            frame.pts = tick
            for packet in video.encode(frame):
                out.mux(packet)
            data = samples[index*SAMPLES:(index+1)*SAMPLES].reshape(1,-1)
            sound = av.AudioFrame.from_ndarray(data, format="s16", layout="stereo")
            sound.sample_rate = 48000
            sound.pts = tick * SAMPLES
            sound.time_base = Fraction(1, 48000)
            for packet in audio.encode(sound):
                out.mux(packet)
        for stream in (video, audio):
            for packet in stream.encode(None):
                out.mux(packet)


def verify(plan, target):
    # Independent decoder executable and original PCM. Check every frame ID and timestamp.
    args = ["ffmpeg", "-v", "error", "-i", str(target)]
    raw = subprocess.check_output(args + ["-an", "-vf", "crop=560:4:0:36", "-fps_mode",
                                         "passthrough", "-f", "rawvideo", "-pix_fmt", "gray", "-"],
                                  timeout=120)
    pixels = np.frombuffer(raw, np.uint8).reshape(-1,4,560)
    ids = ((pixels[:,0,40::80] > 128) @ (2 ** np.arange(7))).tolist()
    assert ids == plan, "Frame order mismatch"
    pts = subprocess.check_output(["ffprobe", "-v", "error", "-select_streams", "v",
                                  "-show_entries", "packet=pts_time", "-of", "csv=p=0",
                                  str(target)], timeout=60)
    assert [Fraction(v) for v in pts.decode().splitlines()] == [
        Fraction(n, RATE) for n in range(len(plan))]
    source = np.fromfile(ROOT/"audio.pcm", "<i2").reshape(-1,SAMPLES,2)
    expected = hashlib.sha256()
    for i in plan:
        expected.update(source[i].tobytes())
    audio_hash = subprocess.check_output(args + ["-vn","-c:a","pcm_s16le","-f","hash","-"],
                                         timeout=120).decode().strip()
    assert audio_hash.split("=")[-1] == expected.hexdigest()
    return dict(frames=len(ids), stereo_sample_frames=len(ids)*SAMPLES, pcm_hash=audio_hash)


def main():
    job = ROOT / "cuts.json"
    job.write_text(json.dumps([(47*i+3) % 100 for i in range(CUTS)]))
    partial = ROOT / "long.partial.mkv"
    start = time.perf_counter()
    plan = json.loads(job.read_text())
    render(plan, partial)
    elapsed = time.perf_counter()-start
    stats = verify(plan, partial)
    stats.update(plan_bytes=job.stat().st_size, output_bytes=partial.stat().st_size,
                 render_s=elapsed, verify_s=time.perf_counter()-start-elapsed)
    partial.replace(ROOT / "long.mkv")
    (ROOT / "long.json").write_text(json.dumps(stats, indent=2))
    print(stats)


if __name__ == "__main__":
    main()
