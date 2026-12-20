# SPDX-License-Identifier: GPL-3.0-only
"""Compare durable linked edits and process-crash recovery on disposable projects."""
import json
import os
from pathlib import Path
import sqlite3
import statistics
import subprocess
import sys
import tempfile
import time
import zlib

OUT = Path("build/storage")
N = 10000


def model():
    return [[i, i % 12, (i // 12) * 240, 240, 1000] for i in range(N)]


def change(state, rev):
    slot = (rev * 137 % (N // 2)) * 2
    for i in (slot, slot + 1):
        state[i][4] += rev
    return slot


def record(rev):
    raw = json.dumps([rev, rev * 137 % (N // 2) * 2, rev]).encode()
    return raw + b" " + str(zlib.crc32(raw)).encode() + b"\n"


def store(path, kind, state):
    if kind == "json":
        with (path / "project.json").open("w") as f:
            json.dump(dict(schema=1, clips=state), f, separators=(",", ":"))
            f.flush()
            os.fsync(f.fileno())
        return (path / "journal").open("ab", buffering=0)
    db = sqlite3.connect(path / "project.db")
    db.execute("PRAGMA journal_mode=WAL")
    db.execute("PRAGMA synchronous=FULL")
    db.execute("PRAGMA user_version=1")
    db.execute("CREATE TABLE clip(id INTEGER PRIMARY KEY, track, start, duration, offset)")
    db.executemany("INSERT INTO clip VALUES(?,?,?,?,?)", state)
    db.commit()
    return db


def commit(f, kind, rev, phase=""):
    if kind == "json":
        data = record(rev)
        if phase == "partial":
            f.write(data[:len(data)//2])
            os.fsync(f.fileno())
            os._exit(17)
        f.write(data)
        os.fsync(f.fileno())
    else:
        slot = (rev * 137 % (N // 2)) * 2
        f.execute("UPDATE clip SET offset=offset+? WHERE id=?", (rev, slot))
        if phase == "partial":
            os._exit(17)
        f.execute("UPDATE clip SET offset=offset+? WHERE id=?", (rev, slot + 1))
        f.commit()
    if phase == "committed":
        os._exit(17)


def load(path, kind):
    if kind == "json":
        doc = json.loads((path / "project.json").read_bytes())
        if doc["schema"] != 1:
            raise ValueError("Unsupported schema")
        state = doc["clips"]
        with (path / "journal").open("rb") as f:
            for rev, line in enumerate(f, 1):
                if not line.endswith(b"\n"):
                    break  # recover the valid prefix
                payload, crc = line.rstrip(b"\n").rsplit(b" ", 1)
                if zlib.crc32(payload) != int(crc):
                    raise ValueError("Journal mismatch")
                revision, slot, delta = json.loads(payload)
                if revision != rev or slot % 2 or not 0 <= slot < N-1:
                    raise ValueError("Invalid linked edit")
                state[slot][4] += delta
                state[slot+1][4] += delta
        return state
    db = sqlite3.connect(path / "project.db")
    try:
        if db.execute("PRAGMA user_version").fetchone()[0] != 1:
            raise ValueError("Unsupported schema")
        return [list(row) for row in db.execute("SELECT * FROM clip ORDER BY id")]
    finally:
        db.close()


def run(path, kind, crash=""):
    state = model()
    begin = time.perf_counter_ns()
    f = store(path, kind, state)
    create = time.perf_counter_ns() - begin
    saves = []
    for rev in range(1, 101):
        change(state, rev)
        t = time.perf_counter_ns()
        commit(f, kind, rev, crash if rev == 100 else "")
        saves.append(time.perf_counter_ns()-t)
    t = time.perf_counter_ns()
    f.close()
    close = time.perf_counter_ns()-t
    size = sum(p.stat().st_size for p in path.iterdir())
    t = time.perf_counter_ns()
    actual = load(path, kind)
    elapsed = time.perf_counter_ns()-t
    if state != actual:
        raise ValueError("Round-trip mismatch")
    return dict(create_ms=create/1e6, commit_us=[x/1000 for x in saves],
                close_ms=close/1e6, bytes=size, open_ms=elapsed/1e6)


def main():
    OUT.mkdir(exist_ok=True, parents=True)
    data = {"json": [], "sqlite": []}
    for repeat in range(8):
        for kind in list(data)[::(-1 if repeat % 2 else 1)]:
            with tempfile.TemporaryDirectory(dir=OUT) as td:
                sample = run(Path(td), kind)
                if repeat:
                    data[kind].append(sample)
    for kind, samples in data.items():
        for phase in ("partial", "committed"):
            with tempfile.TemporaryDirectory(dir=OUT) as td:
                proc = subprocess.run([sys.executable, "-B", __file__, td, kind, phase],
                                      timeout=60)
                assert proc.returncode == 17
                expected = model()
                for rev in range(1, 100 + int(phase == "committed")):
                    change(expected, rev)
                assert load(Path(td), kind) == expected
        saves = sorted(t for s in samples for t in s["commit_us"])
        print(kind, "crash probes passed", {k: statistics.median(s[k] for s in samples)
              for k in ("create_ms", "close_ms", "open_ms", "bytes")},
              "commit_us median/p95", statistics.median(saves), saves[664])
    (OUT / "results.json").write_text(json.dumps(dict(sqlite_version=sqlite3.sqlite_version,
                                                       samples=data, crash_checks=4)))


if __name__ == "__main__":
    if len(sys.argv) > 1:
        run(Path(sys.argv[1]), *sys.argv[2:])
    else:
        main()
