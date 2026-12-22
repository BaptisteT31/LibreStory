# SPDX-License-Identifier: GPL-3.0-only
"""Kill a process that is saving, then compare its project with a separate reader."""

import json
import random
import subprocess
import sys
import tempfile
import threading
from fractions import Fraction
from pathlib import Path


def crc(data, previous=0):
    state = previous ^ 0xFFFFFFFFFFFFFFFF
    for byte in data:
        state ^= byte
        for _ in range(8):
            state = (state >> 1) ^ (0xC96C5795D7870F42 if state & 1 else 0)
    return state ^ 0xFFFFFFFFFFFFFFFF


def edits(folder):
    """Clips and revision, read from the files without the product code."""
    path = next(p for p in (folder / "project.json", folder / "project.prev.json") if p.exists())
    document = json.loads(path.read_text("utf-8"))
    clips = {c["id"]: c for t in document["tracks"] for c in t["clips"]}
    revision, base = document["revision"], None
    while revision != base:
        base, chain = revision, 0
        journal = folder / f"journal-{base}.log"
        for line in journal.read_bytes().splitlines(keepends=True) if journal.exists() else ():
            if not line.endswith(b"\n"):
                break
            total, payload = line[:-1].split(b" ", 1)
            chain = crc(payload, chain)
            assert chain == int(total)
            record = json.loads(payload)
            revision += 1
            assert record["revision"] == revision
            for _, before, after in record["changes"]:
                assert clips[before["id"]] == before
                clips[after["id"]] = after
    return revision, clips


def main():
    worker, rng = sys.argv[1], random.Random(3)
    with tempfile.TemporaryDirectory(prefix="librestory-kill-") as name:
        folder, last = Path(name), 0
        subprocess.run([worker, "create", name], check=True, timeout=30)
        text = (folder / "project.json").read_bytes()
        body, seal = text.rsplit(b',\n"checksum":"', 1)
        assert int(seal[:16], 16) == crc(body)
        first = json.loads(text)["revision"]
        for _ in range(20):
            process = subprocess.Popen([worker, "edit", name], stdout=subprocess.PIPE, text=True)
            started = process.stdout.readline()  # the kill always lands while edits are being saved
            timer = threading.Timer(rng.uniform(.005, .3), process.kill)
            timer.start()
            lines = (started + process.stdout.read()).split("\n")[:-1]  # drops a line cut by the kill
            process.wait(30)
            timer.join()
            acknowledged = int(lines[-1]) if lines else last
            revision, clips = edits(folder)
            shown = subprocess.run([worker, "show", name], capture_output=True, text=True, check=True, timeout=30)
            header, document = shown.stdout.split("\n", 1)
            assert header == f"{revision} 0", header
            assert revision >= acknowledged >= last, (revision, acknowledged, last)
            assert {c["id"]: c for t in json.loads(document)["tracks"] for c in t["clips"]} == clips
            # Every edit adds exactly 1/7 s to one clip, so none was lost or doubled.
            moved = sum((Fraction(*c["in"]) for c in clips.values()), Fraction(0)) - sum(range(2000))
            assert moved == Fraction(revision - first, 7), (moved, revision)
            last = revision
        assert last - first >= 20, last
        print(f"20 kills, {last - first} edits kept")


if __name__ == "__main__":
    main()
