# SPDX-License-Identifier: GPL-3.0-only
"""Run one trial and keep its command, inputs, output, status and logs together.

Usage: python -B experiments/integrated/evidence.py RUN_ID TARGET [OPTION ...]
Results go to the ignored build/evidence/<revision>/<RUN_ID>/ directory. A run
identifier is never reused. The exit status is the status of the trial itself.
"""
import ctypes
import hashlib
import json
import re
from datetime import datetime, timezone
from pathlib import Path
import shutil
import subprocess as sp
import sys

root = Path(__file__).resolve().parents[2]
work = root / "build" / "integrated"


def git(*args):
    return sp.check_output(["git", *args], cwd=root, text=True).strip()


def digest(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def on_ac():
    class Status(ctypes.Structure):
        _fields_ = [(n, ctypes.c_ubyte) for n in ("ac", "flag", "percent", "saver")] + [
            ("life", ctypes.c_ulong), ("full", ctypes.c_ulong)]
    status = Status()
    ctypes.windll.kernel32.GetSystemPowerStatus(ctypes.byref(status))
    return {"ac": status.ac, "battery_percent": status.percent, "saver": status.saver}


def main():
    run_id, target, *options = sys.argv[1:]
    if not all(re.fullmatch(r"[\w.\-]+", part) for part in (run_id, target, *options)):
        raise SystemExit("Unsafe argument")
    dirty = git("status", "--porcelain", "--untracked-files=normal")
    revision = git("rev-parse", "--short", "HEAD") + ("-dirty" if dirty else "")
    dest = root / "build" / "evidence" / revision / run_id
    dest.mkdir(parents=True)
    exe = work / f"{target}.exe"
    record = dict(revision=revision, target=target, options=options, exe_sha256=digest(exe),
                  power=on_ac(), started=datetime.now(timezone.utc).isoformat(),
                  inputs={p.name: digest(p) for p in sorted(work.glob("*.mp4"))
                          if not options or p.name in options or p.stem in "AB"})
    if dirty:
        (dest / "worktree.diff").write_text(git("diff", "HEAD"), encoding="utf-8")
    before = {p: p.stat().st_mtime_ns for p in work.iterdir() if p.is_file()}
    script = str(root / "experiments" / "integrated" / "run.ps1").replace("'", "''")
    command = f"& '{script}' -Target {target}"
    if options:
        command += " -Options " + ",".join(f"'{o}'" for o in options)
    # run.ps1 throws after a nonzero status. Keep the original status too.
    command += "; exit 0"
    command = f"try {{ {command} }} catch {{ [Console]::Error.WriteLine($_); exit 1 }}"
    with (dest / "stdout.txt").open("wb") as out, (dest / "stderr.txt").open("wb") as err:
        status = sp.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", command],
                        cwd=root, stdout=out, stderr=err).returncode
    record.update(finished=datetime.now(timezone.utc).isoformat(), status=status, power_after=on_ac(), logs=[])
    for path in sorted(work.iterdir()):
        if path.suffix in (".csv", ".txt", ".png") and before.get(path) != path.stat().st_mtime_ns:
            shutil.copy2(path, dest)
            record["logs"].append(path.name)
    (dest / "record.json").write_text(json.dumps(record, indent=1), encoding="utf-8")
    sys.stdout.write((dest / "stdout.txt").read_text(encoding="utf-8", errors="replace"))
    errors = (dest / "stderr.txt").read_text(encoding="utf-8", errors="replace").splitlines()
    sys.stdout.write("\n".join(errors[-3:]) + f"\nstatus={status} evidence={dest.relative_to(root)}\n")
    return status


if __name__ == "__main__":
    sys.exit(main())
