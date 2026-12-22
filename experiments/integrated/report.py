# SPDX-License-Identifier: GPL-3.0-only
"""Validate the local evidence and print aggregate data only."""
import csv
import hashlib
import math
from pathlib import Path
from statistics import median

root = Path(__file__).resolve().parents[2] / "build" / "integrated"


def read(name, total, dense=True):
    with (root / f"{name}.csv").open(encoding="ascii", newline="") as src:
        data = [{k: float(v) for k, v in row.items()} for row in csv.DictReader(src)]
    frames = [r["frame"] for r in data]
    if (not data or frames != sorted(set(frames)) or any(not f.is_integer()
            or f < 0 or f >= total for f in frames) or dense and len(data) != total
            or any(not math.isfinite(v) for r in data for v in r.values())):
        raise ValueError(f"{name} has malformed or missing frames")
    return data


def stats(values):
    ordered = sorted(values)
    return "/".join(f"{ordered[math.ceil(q*len(ordered))-1]:.3f}" for q in (.5,.95,.99))


def playback(name, seconds):
    total = seconds * 30
    rows = read(name, total, False)
    last = 0
    for r in rows:
        if not last <= r["begin_sample"] <= r["end_sample"]:
            raise ValueError("Nonmonotonic audio clock")
        last = r["end_sample"]
    if last < (seconds-1)*48000:
        raise ValueError("Truncated playback")
    ready = {int(r["frame"]) for r in rows if r["end_sample"] < (r["frame"] + 1)*1600}
    lost = set(range(total)) - ready
    print(name, "requested", total, "rendered", len(rows), "on time", len(ready),
          "missing", f"{100*len(lost)/total:.3f}%", "in first 18 frames after jumps",
          sum(i >= 180 and i % 180 < 18 for i in lost), "ms", stats(r["render_ms"] for r in rows),
          "peak MiB", max(r["private_mib"] for r in rows))
    def wall_offset(window):
        return median(r["wall_ms"] - r["end_sample"]/48 for r in window)
    print("steady wall minus device change, ms", round(wall_offset(rows[-300:])-wall_offset(rows[300:600]), 3))


def presentation(mode, depth, seconds):
    total = seconds*30
    name = f"swaps-{mode}-{depth}"
    rows = read(name, total, False)
    if any(abs(r["lag_ms"] - (r["clock_sample"]-1600*r["frame"])/48) > .01 for r in rows):
        raise ValueError("Inconsistent swap times")
    print(name, len(rows), "/", total, "distinct swaps", "lag ms",
          stats(r["lag_ms"] for r in rows), "abs >20ms",
          sum(abs(r["lag_ms"]) > 20 for r in rows))


def main():
    for path in sorted(root.glob("*.mp4")):
        print(path.name, hashlib.sha256(path.read_bytes()).hexdigest())
    playback("long-half", 600)
    playback("buffer-half", 600)
    for mode in ("half", "full", "proxy"):
        rows = read(f"stress-{mode}", 360)
        if sum(r["source"] < 0 for r in rows) != 30:
            raise ValueError("Missing gap")
        print(mode, "stress fps", round(360000/sum(r["render_ms"] for r in rows), 2),
              "ms", stats(r["render_ms"] for r in rows), "peak MiB", max(r["private_mib"] for r in rows))
        exceptional = sum(r["render_ms"] for r in rows
                          if 180 <= r["frame"] < 195 or r["frame"] % 15 == 0)
        print("reverse and other slot starts, % of time",
              round(100*exceptional/sum(r["render_ms"] for r in rows), 2))
        presentation(mode, 16, 24)
        if (root / f"swaps-{mode}-16-pre4.csv").exists():
            presentation(mode, "16-pre4", 24)
    presentation("half", 0, 24)
    for index in (0, 1):
        for clip in ("A", "B"):
            name = f"gpu-{index}-{clip}"
            rows = read(name, 100, False)
            if [r["frame"] for r in rows] != list(range(10, 100)):
                raise ValueError(f"{name} did not complete")
            print(name, *(stats(r[k] for r in rows) for k in ("local_ms", "readback_ms", "upload_ms")))


if __name__ == "__main__":
    main()
