# SPDX-License-Identifier: GPL-3.0-only
"""Locate late frames of archived device clock runs.

Usage: python -B experiments/integrated/stage_report.py EVIDENCE_DIR ...
post   timer and GUI thread, from the frame boundary to the update request
paint  wait for the render thread and its synchronization
swap   render, present and return to the swap callback
"""
import csv
from pathlib import Path
import re
import sys


def rank(values, q):
    ordered = sorted(values)
    return ordered[max(0, -int(-len(ordered) * q // 1) - 1)]


def main():
    for folder in map(Path, sys.argv[1:]):
        detail, = folder.glob("*-stages.csv")
        with detail.open(newline="", encoding="ascii") as source:
            rows = [{k: int(v) for k, v in row.items()} for row in csv.DictReader(source)]
        with (folder / detail.name.replace("-stages", "")).open(newline="", encoding="ascii") as source:
            lag = {int(r["frame"]): (int(r["sample"]) - int(r["target_sample"])) / 48 for r in csv.DictReader(source)}
        if len(rows) != len(lag) or not rows:
            raise ValueError(f"{folder}: incomplete stages")
        # The device clock starts after the wall clock. Use the median offset.
        base = rank([r["posted_us"] - r["due_us"] for r in rows], .5)
        stages = {"post": [(r["posted_us"] - r["due_us"] - base) / 1000 for r in rows],
                  "paint": [(r["painted_us"] - r["posted_us"]) / 1000 for r in rows],
                  "swap": [(r["swapped_us"] - r["painted_us"]) / 1000 for r in rows]}
        typical = {k: rank(v, .5) for k, v in stages.items()}
        late = [i for i, r in enumerate(rows) if lag[r["frame"]] > 20]
        clusters = sum(1 for k, i in enumerate(late) if not k or rows[i]["frame"] - rows[late[k - 1]]["frame"] > 3)
        blame = {k: 0 for k in stages}
        for i in late:
            blame[max(stages, key=lambda k: stages[k][i] - typical[k])] += 1
        values = list(lag.values())
        policy = re.search(r"policy=.*", (folder / "stdout.txt").read_text())
        print(folder.name, policy[0] if policy else "", f"frames={len(rows)} late={len(late)} clusters={clusters}",
              f"lag p1={rank(values, .01):.2f} p50={rank(values, .5):.2f} p99={rank(values, .99):.2f} max={max(values):.2f}",
              "blame", blame)
        for name, v in stages.items():
            print(f"  {name}: p50={rank(v, .5):.2f} p95={rank(v, .95):.2f} p99={rank(v, .99):.2f} p999={rank(v, .999):.2f} max={max(v):.2f}")


if __name__ == "__main__":
    main()
