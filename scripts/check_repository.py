# SPDX-License-Identifier: GPL-3.0-only
"""Check license headers, text format, document links, sizes and secret formats."""

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = {".cpp", ".hpp", ".py", ".ps1", ".rs", ".qml", ".hlsl", ".cmake"}
BINARY = {".exe", ".dll", ".pdb", ".lib", ".a", ".mp4", ".mov", ".mkv", ".wav", ".webm", ".zip", ".7z"}
SECRETS = re.compile(r"gh[pousr]_[A-Za-z0-9]{30,}|github_pat_\w{30,}|AKIA[0-9A-Z]{16}|sk-[A-Za-z0-9_-]{32,}"
                     r"|-----BEGIN [A-Z ]*PRIVATE KEY-----|[A-Z]:\\Users\\(?!you\\)[^\\\s]+\\")


def slug(heading):
    text = re.sub(r"\[([^]]*)]\([^)]*\)", r"\1", heading).strip().lower()
    return re.sub(r"[^\w\- ]", "", text).replace(" ", "-")


def links(path, text):
    """Relative links whose target file or heading does not exist."""
    prose = re.sub(r"```.*?```", "", text, flags=re.S)
    for target in re.findall(r"\[[^]]*]\(([^)\s]+)\)", prose):
        if re.match(r"[a-z]+:", target):
            continue
        name, _, anchor = target.partition("#")
        file = (path.parent / name).resolve() if name else path
        if not file.exists():
            yield f"missing link target {target}"
        elif anchor and file.suffix == ".md":
            headings = re.findall(r"^#+ (.+)$", file.read_text(encoding="utf-8"), re.M)
            if anchor not in map(slug, headings):
                yield f"missing heading {target}"


def check(path):
    if path.suffix.lower() in BINARY:
        yield "binary or media file"
        return
    data = path.read_bytes()
    if len(data) > 500_000:
        yield "larger than 500 kB"
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError:
        yield "not UTF-8 text"
        return
    if "\0" in text:
        yield "binary content"
    if text and not text.endswith("\n"):
        yield "no final newline"
    if path.name != "LICENSE" and re.search(r"[ \t]\r?$", text, re.M):
        yield "trailing whitespace"
    if (path.suffix in SOURCE or path.name == "CMakeLists.txt") and \
            "SPDX-License-Identifier: GPL-3.0-only" not in "\n".join(text.splitlines()[:3]):
        yield "no SPDX license header"
    if SECRETS.search(text):
        yield "possible secret or personal path"
    if path.suffix == ".md":
        yield from links(path, text)


def main():
    listed = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
                            cwd=ROOT, capture_output=True, check=True).stdout.decode().split("\0")
    files = [ROOT / name for name in listed if name and (ROOT / name).is_file()]
    problems = [f"{path.relative_to(ROOT).as_posix()}: {problem}" for path in files for problem in check(path)]
    if problems:
        sys.exit("\n".join(problems))
    print(f"{len(files)} files ok")


if __name__ == "__main__":
    main()
