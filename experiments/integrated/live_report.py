# SPDX-License-Identifier: GPL-3.0-only
"""Inspect hardware playback logs, never infer skipped markers from nearby swaps."""
from pathlib import Path
import math
import csv
from statistics import median
import argparse
import sys

out = Path(__file__).resolve().parents[2] / "build" / "integrated"


def percentile(values, p):
    return sorted(values)[math.ceil(len(values)*p)-1]


def target(n):
    return (n*48000*1001+15000)//30000


def analyze(name, progress=False, folder=None):
    """Print the observations and return the names of failed strict limits.

    An incomplete or inconsistent log raises instead of returning a verdict.
    """
    out = folder or globals()["out"]
    with (out / (name+".csv")).open(newline="", encoding="ascii") as f:
        rows = list(csv.DictReader(f))
    if not rows:
        raise ValueError("No presentations")
    state = (out / (name+".txt")).read_text(encoding="ascii")
    info = dict(field.split("=") for field in state.split())
    if not progress and not state:
        raise ValueError("Incomplete run")
    last = -1
    clock = elapsed = 0
    holes = 0
    per_frame, markers, wall = [], {}, []
    for row in rows:
        n, sample, pos, us, flash, end = map(int, row.values())
        if not (last < n < 108000 and clock <= pos <= end and elapsed <= us):
            raise ValueError(("Clock or frame order", n, pos, end))
        if sample != target(n) or flash != int(n % 899 == 7 or n == 107999):
            raise ValueError(("Wrong sample or flash", n))
        if n-last > 1:
            holes += 1
        delta = (pos-sample)/48
        if flash:
            markers[n] = delta
        per_frame.append(delta)
        wall.append(us/1000 - pos/48)
        last, clock, elapsed = n, pos, us
    frames = int(info["frames"]) if state else last+1
    if state:
        if name == "hour" and frames != 108000:
            raise ValueError("Wrong length")
        expected_pulses = sum(i % 899 == 7 or i == 107999 for i in range(frames))
        for field, expected in (("swaps",len(rows)), ("flashes",len(markers)),
                                ("pulses",expected_pulses)):
            if int(info[field]) != expected:
                raise ValueError(f"{field} mismatch")
        if abs(int(info["samples"])-target(frames))>480 or last>=frames:
            raise ValueError("Device did not finish")
        if abs(float(info["elapsed_ms"])-target(frames)/48)>2000:
            raise ValueError("Unexpected wall duration")
        print(state.strip())
    abs_lag = list(map(abs, per_frame))
    print("seconds", round(elapsed/1e6,3), "swapped",len(rows), "missing",frames-len(rows),
          "gaps",holes+int(last+1<frames), "abs_ms_p50_p95_p99_max",
          *(round(percentile(abs_lag,q),4) for q in (.5,.95,.99,1.)),
          "over_20_ms",sum(v>20 for v in abs_lag))
    print("wall_minus_device_change_ms", round(median(wall[-300:])-median(wall[:300]),4))
    expected = [n for n in range(frames) if n%899==7 or n==107999]
    missing = [i for i in expected if i not in markers]
    print("markers",len(markers),"/",len(expected),"missing",missing)
    if not markers:
        raise ValueError("No marker observation")
    values = list(markers.values())
    absolute = max(map(abs, values))
    spread = max(values)-min(values)
    print("marker_ms_first_last_max_abs_range", *(round(v,5) for v in
          (values[0],values[-1],absolute,spread)))
    if not missing:
        print("marker_change_ms",round(values[-1]-values[0],5))
    if len(values)>=20:
        print("marker_change_between_first_last_ten_medians_ms",
              round(median(values[-10:])-median(values[:10]),5))
    if not state:
        return ["incomplete"]
    limits = {"missing_marker": bool(missing), "absolute_offset": absolute > 20,
              "marker_range": spread > 5, "empty_queue": int(info["empty"]) != 0}
    failed = [key for key, bad in limits.items() if bad]
    print("marker_limits", "fail" if failed else "pass", *failed)
    return failed


def check(name, folder=None):
    """0 when every strict limit holds, 1 on a failed limit, 2 on bad evidence."""
    try:
        failed = analyze(name, folder=folder)
    except (ValueError, KeyError, TypeError, OSError) as error:
        print("verdict=invalid", f"run={name}", repr(error))
        return 2
    print("verdict=" + ("fail" if failed else "pass"), f"run={name}",
          "" if name == "hour" else "(a pilot never qualifies the hour)")
    return int(bool(failed))


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--short",action="store_true")
    p.add_argument("--progress",action="store_true")
    p.add_argument("--check",action="store_true",
                   help="Return 1 when a strict limit fails and 2 when the evidence is unusable")
    opts = p.parse_args()
    if opts.check and opts.progress:
        p.error("A run in progress has no verdict")
    label = "short" if opts.short else "hour"
    if opts.check:
        sys.exit(check(label))
    analyze(label,opts.progress)
