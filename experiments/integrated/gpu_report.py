# SPDX-License-Identifier: GPL-3.0-only
"""Summarize measured frame IDs, not requests. Raw timing files stay in build/."""
from collections import defaultdict
from statistics import mean
import argparse
import csv
import math
from report import root, read, stats


def reverse(mode):
    rows = defaultdict(list)
    with (root / f"reverse-{mode}.csv").open(encoding="ascii", newline="") as src:
        for record in csv.DictReader(src):
            r = {k:float(v) for k,v in record.items()}
            rows[r["pass"]].append(r)
    if set(rows) != {0,1,2,3}:
        raise ValueError(f"{mode} pass count")
    cached, direct = [], []
    for key, group in rows.items():
        enabled = key in (1,2)
        if ([r["frame"] for r in group] != list(range(180,195))
                or any(r["cached"] != enabled or not math.isfinite(r["ms"]) or r["ms"]<0 for r in group)):
            raise ValueError(f"{mode} invalid reverse log")
        column = "overlay_seeks" if "overlay_seeks" in group[-1] else "seeks"
        if group[-1][column] != (1 if enabled else 15):
            raise ValueError(f"{mode} wrong number of seeks")
        (cached if enabled else direct).append(sum(r["ms"] for r in group))
    print(mode, "direct/cached mean ms", *(round(mean(x),2) for x in (direct,cached)),
          "speedup", round(mean(direct)/mean(cached),2))


def kernel(device, job):
    name = f"{job}-gpu{device}-full"
    rows = read(name,360)
    render = [r["ms"] for r in rows]
    if min(render)<=0 or not all(r["cached"] for r in rows):
        raise ValueError("Invalid kernel timing")
    back = rows[180:195]
    if job=="warm" and (back[-1]["overlay_copies"] != rows[179]["overlay_copies"] or
                        back[-1]["overlay_decoded"] != rows[179]["overlay_decoded"]):
        raise ValueError("Prepared interval still touches the decoder")
    if job=="tiles" and any(r["overlay_decoded"] or r["overlay_copies"] for r in rows):
        raise ValueError("Unexpected decoder work on the prepared layer")
    print(name, "fps", round(360000/sum(render),2), "p50/p95/p99 ms", stats(render),
          "reverse ms",round(sum(r["ms"] for r in back),2),
          "first reversed ms",round(back[0]["ms"],2))


def swaps(name,seconds):
    total = seconds*30
    rows = read(name,total,False)
    if rows[-1]["frame"] < total-30:
        raise ValueError(f"{name} incomplete log")
    previous = -1
    reverse_count = 0
    for r in rows:
        pos, frame = r["clock_sample"], int(r["frame"])
        if pos<previous or abs(r["lag_ms"] - (pos-1600*frame)/48)>.01:
            raise ValueError(f"{name} clock error")
        previous=pos
        reverse_count += 180<=frame%360<195
    possible=sum(180<=frame%360<195 for frame in range(total))
    late=sum(abs(r["lag_ms"])>20 for r in rows)
    print(name, f"swaps {len(rows)}/{total}", "missing %",round(100*(total-len(rows))/total,3),
          f"reverse {reverse_count}/{possible}", "abs lag p50/p95/p99 ms",stats(abs(r["lag_ms"]) for r in rows),
          "abs >20ms",late)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--tiles",action="store_true",help="Include the bounded cutaway cache")
    parser.add_argument("--intel-tiles",action="store_true",help="Also check the longer Intel tile run")
    parser.add_argument("--memory",action="store_true",help="Report aggregate residency by launch order")
    parser.add_argument("--soak",type=int,help="Also require both longer warm runs in seconds")
    opts = parser.parse_args()
    for mode in ("proxy","half","full","gpu0-full","gpu1-full"):
        reverse(mode)
    for index,name in enumerate(("intel","nvidia")):
        for job in ("stress","warm"):
            kernel(index,job)
        for policy in ("cold","warm"):
            swaps(f"swaps-{name}-16-{policy}-24",24)
        if opts.tiles:
            kernel(index,"tiles")
            swaps(f"swaps-{name}-16-tiles-24",24)
        if opts.soak:
            swaps(f"swaps-{name}-16-warm-{opts.soak}",opts.soak)

    if opts.intel_tiles:
        swaps("swaps-intel-16-tiles-600",600)
    if opts.memory:
        samples=defaultdict(list)
        with (root/"residency.csv").open(newline="",encoding="ascii") as src:
            for row in csv.DictReader(src):
                samples[int(row["run"])].append(row)
        if set(samples)!={1,2}:
            raise ValueError("Need samples from two studio launches in sequence")
        for index,rows in samples.items():
            print("run", index, "samples",len(rows), "peak MiB",
                  {key:round(max(int(r[key]) for r in rows)/1048576,1)
                   for key in ("private_bytes","dedicated_bytes","shared_bytes","committed_bytes")})


if __name__=="__main__":
    main()
