# SPDX-License-Identifier: GPL-3.0-only
"""Bring the files in apps/desktop/languages up to date with the texts of the program, or check them.

    python scripts/translations.py             after a text was added or changed
    python scripts/translations.py --add pt    a new language, by its code
    python scripts/translations.py --check     what ctest runs
    python scripts/translations.py --complete  also fails for a text without a translation
"""

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ElementTree
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / "apps" / "desktop"
FOLDER = SOURCE / "languages"


def update(lupdate, folder, names):
    # The program is written in English, so its file only has the plurals.
    for only, files in (["-pluralonly"], [name for name in names if name == "librestory_en.ts"]), ([], [name for name in names if name != "librestory_en.ts"]):
        if files:
            done = subprocess.run([lupdate, "-silent", "-no-obsolete", "-locations", "none", *only, "-I", ROOT, SOURCE, "-ts",
                                   *(folder / name for name in files)], capture_output=True, text=True, errors="replace")
            if done.returncode:
                sys.exit(done.stderr or done.stdout)


def problems(path):
    """Mistakes in a file, and the texts that it does not translate."""
    wrong, missing = [], []
    for message in ElementTree.parse(path).getroot().iter("message"):
        source, translation = message.findtext("source"), message.find("translation")
        forms = [form.text or "" for form in translation.findall("numerusform")] or [translation.text or ""]
        if translation.get("type") == "unfinished" or not all(forms):
            missing.append(source)
            continue
        for form in forms:
            # A singular can say "one file" without the number.
            if set(re.findall(r"%\d", source)) != set(re.findall(r"%\d", form)) or "%n" in form and message.get("numerus") != "yes":
                wrong.append(f"{path.name}: other %1 or %n than in the text: {source!r} is {form!r}")
            if source != source.strip() and (source[0].isspace() != form[0].isspace() or source[-1].isspace() != form[-1].isspace()):
                wrong.append(f"{path.name}: a space at an end is lost: {source!r}")
        if message.get("numerus") == "yes" and "%n" not in forms[-1]:
            wrong.append(f"{path.name}: the plural has no %n: {source!r}")
    return wrong, missing


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--qt", type=Path, default=Path("C:/Qt/6.8.1/mingw_64"))
    parser.add_argument("--add", metavar="CODE")
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--complete", action="store_true")
    options = parser.parse_args()
    lupdate = shutil.which("lupdate", path=options.qt / "bin")
    if not lupdate:
        sys.exit(f"No lupdate in {options.qt / 'bin'}. Use --qt for the folder of Qt.")
    names = sorted(path.name for path in FOLDER.glob("librestory_*.ts"))
    if options.add:
        if not re.fullmatch(r"[a-z]{2,3}(_[A-Z][A-Za-z]{1,3})?", options.add):
            sys.exit("A code is like pt or pt_BR.")
        names = [f"librestory_{options.add}.ts"]
        if (FOLDER / names[0]).exists():
            sys.exit(f"{names[0]} is there already.")
    bad = []
    if options.check or options.complete:
        with tempfile.TemporaryDirectory() as folder:
            for name in names:
                shutil.copy2(FOLDER / name, folder)
            update(lupdate, Path(folder), names)
            text = lambda path: path.read_text(encoding="utf-8").splitlines()
            bad += [f"{name} is older than the texts of the program. Run python scripts/translations.py" for name in names
                    if text(FOLDER / name) != text(Path(folder) / name)]
    else:
        update(lupdate, FOLDER, names)
    for name in names:
        wrong, missing = problems(FOLDER / name)
        bad += wrong
        print(f"{name}: {len(missing)} without a translation")
        for source in missing if options.complete else missing[:5]:
            print(f"    {source}")
        if missing and options.complete:
            bad.append(f"{name} is not complete")
    if bad:
        sys.exit("\n".join(bad))


if __name__ == "__main__":
    main()
