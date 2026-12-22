# SPDX-License-Identifier: GPL-3.0-only
"""Decode all samples and frames, including timestamps, with an independent FFmpeg build."""
from fractions import Fraction
from pathlib import Path
import subprocess as sp
import sys
import numpy as np

root = Path(__file__).resolve().parents[2] / "build"
sys.path.insert(0, str(root / "deps" / "python"))
import av

out = root / "integrated"
movie = out / "sync.mov"


def verify():
    events = []
    pulses = []
    frames = samples = 0
    with av.open(str(movie)) as container:
        for f in container.decode():
            t = f.pts * f.time_base
            if isinstance(f, av.VideoFrame):
                if t != Fraction(frames * 1001, 30000):
                    raise ValueError(f"Video discontinuity at {frames}")
                if f.to_ndarray(format="gray")[0, 0] > 128:
                    events.append(t)
                frames += 1
            else:
                if t != Fraction(samples, 48000):
                    raise ValueError(f"Audio discontinuity at {samples}")
                pcm = f.to_ndarray().ravel()
                pulses.extend(t + Fraction(int(i), 48000) for i in np.flatnonzero(pcm))
                samples += f.samples
    expected = [n for n in range(108000) if n % 899 == 7 or n == 107999]
    if (frames, samples) != (108000, 172972800) or len(pulses) != len(expected):
        raise ValueError((frames, samples, len(pulses)))
    if events != [Fraction(i*1001, 30000) for i in expected]:
        raise ValueError("Missing or displaced flash")

    def errors(marks):
        delta = [float((a-v)*1000) for a, v in zip(marks, events, strict=True)]
        return max(map(abs, delta)), max(delta)-min(delta), delta[-1]-delta[0]

    measured = errors(pulses)
    biased = errors([Fraction(i*1602, 48000) for i in expected])
    print("frames samples markers", frames, samples, len(events))
    print("max_abs_ms range_ms end_minus_start_ms", measured, "per_frame_control", biased)
    if measured[0] > 1000/96000 or measured[1] > 1000/48000 or biased[1] < 5:
        raise ValueError("Timing invariant failed")


if __name__ == "__main__":
    sp.run(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pixel_format", "gray",
            "-video_size", "16x16", "-framerate", "30000/1001", "-i", "flash.gray",
            "-f", "s16le", "-ar", "48000", "-ac", "1", "-i", "impulse.s16",
            "-c:v", "png", "-threads:v", "2", "-video_track_timescale", "30000",
            "-c:a", "pcm_s16le", movie.name], cwd=out, check=True)
    verify()
