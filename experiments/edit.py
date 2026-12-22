# SPDX-License-Identifier: GPL-3.0-only
"""Windows x64. Run from repository root with rustc and g++ on PATH."""
import ctypes as c
import hashlib
import json
from pathlib import Path
import random
import statistics
import subprocess
import sys
import time

OUT = Path("build/edits")
OUT.mkdir(parents=True, exist_ok=True)
N = 10000
Row = c.c_int64 * 3


def rows(data):
    return (Row * len(data))(*(Row(*row) for row in data))


def fixture():
    rng = random.Random(73)
    model = [[i // 12 * 240, 240, 1000] for i in range(N)]
    initial = rows(model)
    edits = [(rng.randrange(N // 2 - 6), rng.randint(-7, 7), rng.randint(-7, 7))
             for _ in range(50000)]
    for pair, roll, slip in edits:
        for i in (pair * 2, pair * 2 + 1):
            a, b = model[i], model[i + 12]
            a[1] += roll
            a[2] += slip
            b[0] += roll
            b[1] -= roll
            b[2] += roll
            assert min(a[1:] + b[1:]) > 0
    return (initial, rows(edits), rows([(i, -r, -s) for i, r, s in reversed(edits)]),
            bytes(rows(model)))


def build():
    libs, metrics = {}, {}
    for key, command in {
        "cpp": ["g++", "-std=c++20", "-O3", "-DNDEBUG", "-shared", "experiments/edit.cpp"],
        "rust": ["rustc", "--edition=2021", "-C", "opt-level=3", "--crate-type=cdylib",
                 "experiments/edit.rs"],
    }.items():
        path = (OUT / (key + ".dll")).resolve()
        start = time.perf_counter()
        subprocess.run(command + ["-o", str(path)], check=True)
        metrics[key] = dict(build_s=time.perf_counter()-start, bytes=path.stat().st_size,
                            compiler=subprocess.check_output([command[0], "--version"],
                                                             text=True).splitlines()[0])
        fn = c.CDLL(str(path)).replay
        fn.argtypes = [c.POINTER(Row), c.c_size_t, c.POINTER(Row), c.c_size_t]
        fn.restype = c.c_int64
        libs[key] = fn
    return libs, metrics


def process_sample(key):
    """Whole process working set, including Python, fixture creation and oracle."""
    import psutil
    initial, edits, inverse, expected = fixture()
    fn = c.CDLL(str((OUT / (key + ".dll")).resolve())).replay
    fn.argtypes = [c.POINTER(Row), c.c_size_t, c.POINTER(Row), c.c_size_t]
    fn.restype = c.c_int64
    state = type(initial).from_buffer_copy(initial)
    assert fn(state, N, edits, len(edits)) == 0 and bytes(state) == expected
    assert fn(state, N, inverse, len(inverse)) == 0 and bytes(state) == bytes(initial)
    pair = rows([(3, 1, 1), (3, -1, -1)])
    start = time.perf_counter_ns()
    for _ in range(50000):
        fn(state, N, pair, 2)
    elapsed = time.perf_counter_ns() - start
    assert bytes(state) == bytes(initial)
    print(json.dumps(dict(process_peak_bytes=psutil.Process().memory_info().peak_wset,
                          ctypes_pair_ns=elapsed/50000)))


def main():
    libs, result = build()
    initial, edits, inverse, expected = fixture()
    bad = rows([(-1, 0, 0), (4994, 1, 0), (0, 9, 0)])
    for key, fn in libs.items():
        assert fn(initial, N, bad, len(bad)) == len(bad)
        state = type(initial).from_buffer_copy(initial)
        state[0][1] = state[1][1] = 1
        before = bytes(state)
        assert fn(state, N, rows([(0, -1, 0)]), 1) == 1 and bytes(state) == before
        result[key].update(forward_us=[], undo_us=[])
    for run in range(35):
        for key in list(libs)[::(-1 if run % 2 else 1)]:
            fn = libs[key]
            state = type(initial).from_buffer_copy(initial)
            for label, script, oracle in (("forward_us", edits, expected),
                                          ("undo_us", inverse, bytes(initial))):
                start = time.perf_counter_ns()
                rejected = fn(state, N, script, len(script))
                elapsed = (time.perf_counter_ns() - start) / 1000
                assert rejected == 0 and bytes(state) == oracle
                if run >= 4:
                    result[key][label].append(elapsed)
    for key, row in result.items():
        row["isolated"] = [json.loads(subprocess.check_output(
            [sys.executable, "-B", __file__, key], timeout=30)) for _ in range(5)]
        for field in ("process_peak_bytes", "ctypes_pair_ns"):
            row[field] = statistics.median(x[field] for x in row["isolated"])
        for label in ("forward_us", "undo_us"):
            values = row[label]
            row[label + "_median"] = statistics.median(values)
            row[label + "_p95"] = sorted(values)[29]
        print(key, {k:v for k,v in row.items() if not isinstance(v, list)})
    result.update(clips=N, operations=len(edits), state_bytes=len(expected),
                  inverse_bytes=c.sizeof(inverse), edited_sha256=hashlib.sha256(expected).hexdigest())
    (OUT / "results.json").write_text(json.dumps(result, indent=2))


if __name__ == "__main__":
    if len(sys.argv) == 1:
        main()
    elif sys.argv[1:] in (["rust"], ["cpp"]):
        process_sample(sys.argv[1])
    else:
        raise SystemExit("Expected no arguments, cpp or rust")
