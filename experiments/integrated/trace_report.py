# SPDX-License-Identifier: GPL-3.0-only
"""Classify every planned frame of archived monitor runs.

Usage: python -B experiments/integrated/trace_report.py EVIDENCE_DIR ...
Each directory holds one swaps-*.csv and the matching trace-*.csv.
"""
from collections import Counter, defaultdict
import csv
import math
from pathlib import Path
import re
from statistics import mean, median
import sys


def rank(values, q):
    ordered = sorted(values)
    return ordered[max(0, math.ceil(len(ordered) * q) - 1)] if ordered else float("nan")


def load(folder):
    trace, = Path(folder).glob("trace-*.csv")
    swaps = trace.with_name(trace.name.replace("trace-", "swaps-", 1))
    with trace.open(newline="", encoding="ascii") as source:
        rows = [{k: float(v) for k, v in row.items()} for row in csv.DictReader(source)]
    with swaps.open(newline="", encoding="ascii") as source:
        lag = {int(r["frame"]): float(r["lag_ms"]) for r in csv.DictReader(source)}
    if [int(r["frame"]) for r in rows] != list(range(len(rows))) or not lag:
        raise ValueError(f"{folder}: incomplete trace")
    return trace.stem.removeprefix("trace-"), rows, lag


def analyze(folder):
    name, rows, lag = load(folder)
    reasons, places = Counter(), Counter()
    for row in rows:
        n = int(row["frame"])
        if n in lag:
            continue
        # Order matters: each lost frame has exactly one first cause.
        if row["asked"] < 0:
            reasons["never-requested"] += 1
        elif row["shown"] < 0:
            reasons["superseded-in-queue"] += 1
        else:
            reasons["shown-without-swap"] += 1
        place = n % 180
        places["jump" if n >= 164 and (place >= 164 or place < 18) else "steady"] += 1
    cost = [r["end"] - r["begin"] for r in rows if r["end"] >= 0]
    idle = [b["begin"] - a["end"] for a, b in zip(rows, rows[1:])
            if a["end"] >= 0 and b["begin"] >= 0 and b["depth"] < 15]
    seeks = [r["end"] - r["begin"] for r in rows if r["seeks"] > 0 and int(r["frame"]) % 180 == 0]
    reverse = sum(180 <= n % 360 < 195 for n in lag)
    absolute = [abs(v) for v in lag.values()]
    return dict(name=name, frames=len(rows), missing=len(rows) - len(lag), reasons=dict(reasons), places=dict(places),
                lag_p95=rank(absolute, .95), lag_p99=rank(absolute, .99), over20=sum(v > 20 for v in absolute),
                submit_p50=median(cost), submit_p95=rank(cost, .95), jump_submit=mean(seeks) if seeks else float("nan"),
                idle_p95=rank(idle, .95), reverse=reverse, decoded=sum(r["decoded"] for r in rows))


def main():
    groups = defaultdict(list)
    for folder in sys.argv[1:]:
        result = analyze(folder)
        groups[result["name"]].append(result)
        print(result["name"], Path(folder).name, f"missing {result['missing']}/{result['frames']}",
              result["reasons"], result["places"],
              " ".join(f"{k}={result[k]:.2f}" for k in ("lag_p95", "lag_p99", "submit_p50", "submit_p95",
                                                        "jump_submit", "idle_p95")),
              f"over20={result['over20']} reverse={result['reverse']} decoded={result['decoded']:.0f}")
    print()
    for name, runs in sorted(groups.items()):
        print(name, "runs", len(runs), "missing", [r["missing"] for r in runs],
              f"mean_missing_pct {100 * mean(r['missing'] / r['frames'] for r in runs):.3f}",
              "lag_p95", [round(r["lag_p95"], 2) for r in runs], "over20", [r["over20"] for r in runs])


if __name__ == "__main__":
    main()
