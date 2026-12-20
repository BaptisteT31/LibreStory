# SPDX-License-Identifier: GPL-3.0-only
"""Build a private, disposable MSYS2 runtime from a pinned set of packages.

Requires Python 3.14 for zstd and curl.exe on Windows. Never install globally.
"""
import argparse
import concurrent.futures
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tarfile

ROOT = Path("build/deps")
MODULES = {"libmltcore.dll", "libmltavformat.dll", "libmltplus.dll",
           "libmltresample.dll", "libmltxml.dll", "libmltswscale.dll"}
BASE = "https://repo.msys2.org/mingw/ucrt64/"


def obtain(item):
    filename, digest = item
    if not re.fullmatch(r"mingw-w64-ucrt-x86_64-[\w.+~-]+\.pkg\.tar\.zst", filename):
        raise ValueError(filename)
    archive = ROOT / filename
    if not archive.exists():
        subprocess.run(["curl.exe", "--fail", "--silent", "--show-error", "--location",
                        "--proto", "=https", "--retry", "2", "--max-time", "180",
                        "--output", str(archive), BASE+filename], check=True)
    with archive.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
            raise ValueError(f"Package checksum mismatch: {filename}")
    return archive


def extract(archive):
    with tarfile.open(archive) as package:
        for member in package.getmembers():
            path = Path(member.name)
            if member.name == "ucrt64/bin/zlib1.dll" and member.islnk():
                # The compatibility package also exposes libz-1.dll as zlib1.dll.
                (ROOT / path).write_bytes(package.extractfile(member).read())
                continue
            if not member.isfile() or not member.name.startswith("ucrt64/"):
                continue
            runtime = member.name.startswith("ucrt64/bin/") and (
                path.suffix.lower() == ".dll" or path.name in {"melt.exe", "ffmpeg.exe", "ffprobe.exe"})
            plugin = member.name.startswith("ucrt64/lib/mlt/") and path.name in MODULES
            headers = "-ffmpeg-" in archive.name and member.name.startswith(
                ("ucrt64/include/", "ucrt64/lib/lib"))
            if runtime or plugin or headers or member.name.startswith("ucrt64/share/mlt/"):
                package.extract(member, ROOT, filter="data")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--verify-only", action="store_true", help="Only verify cached packages")
    args = parser.parse_args()
    lock = json.loads(Path(__file__).with_name("msys2.lock.json").read_text())
    ROOT.mkdir(exist_ok=True, parents=True)
    if args.verify_only and any(not (ROOT / name).is_file() for name in lock):
        raise SystemExit("Missing cached packages")
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        archives = list(pool.map(obtain, sorted(lock.items())))
    print(f"Verified {len(archives)} packages")
    if args.verify_only:
        return
    if (ROOT / "ucrt64").exists():
        raise SystemExit("Use a fresh build/deps/ucrt64 location")
    for archive in archives:
        extract(archive)
    print("Runtime ready under build/deps/ucrt64")


if __name__ == "__main__":
    main()
