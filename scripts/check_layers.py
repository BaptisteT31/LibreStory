# SPDX-License-Identifier: GPL-3.0-only
"""Fail if the core depends on anything but itself and the C++ standard library."""

import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FORBIDDEN = re.compile(r"qt\d|avcodec|avformat|avutil|swscale|swresample|d3d|dxgi|opengl|vulkan|ws2_32|winhttp|wininet", re.I)


def main():
    problems = []
    for path in sorted((ROOT / "core").rglob("*.[hc]pp")):
        for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            found = re.match(r'\s*#\s*include\s*(<([^>]+)>|"([^"]+)")', line)
            if not found:
                continue
            system, local = found.group(2), found.group(3)
            if (system and re.search(r"[./A-Z]", system)) or (local and not local.startswith("core/")):
                problems.append(f"{path.relative_to(ROOT)}:{number}: {found.group(1)}")
    objdump = shutil.which("objdump")
    if len(sys.argv) > 1 and objdump:
        listing = subprocess.run([objdump, "-p", sys.argv[1]], capture_output=True, text=True, check=True).stdout
        linked = re.findall(r"(?:DLL Name:|NEEDED)\s+(\S+)", listing)
        print("links", ", ".join(linked))
        problems += [f"{sys.argv[1]}: {name}" for name in linked if FORBIDDEN.search(name)]
    if problems:
        sys.exit("Forbidden dependency\n" + "\n".join(problems))
    print("core layering ok")


if __name__ == "__main__":
    main()
