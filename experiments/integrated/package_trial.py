# SPDX-License-Identifier: GPL-3.0-only
"""Stage the monitor trial with its exact runtime and run it in isolation.

Local experiment only. The output goes to a new directory below build/package
and must not be distributed: the source offer and the license texts are missing.
Checks: PE dependency closure, a stripped environment, a path with spaces and an
accent, the origin of every loaded module, sockets, and a run without a GPU.
"""
import argparse
from collections import defaultdict
import csv
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
import tarfile
import time

root = Path(__file__).resolve().parents[2]
ucrt = root / "build" / "deps" / "ucrt64"
system = Path(os.environ["SystemRoot"]) / "System32"


def imports(path, objdump):
    text = sp.check_output([str(objdump), "-p", str(path)], text=True, errors="replace")
    return sorted(set(re.findall(r"DLL Name: (\S+)", text)), key=str.lower)


def packages():
    """Map every packaged file name to its MSYS2 package and license."""
    owners, licenses = {}, {}
    lock = json.loads((root / "experiments" / "msys2.lock.json").read_text(encoding="utf-8"))
    pinned = {name.rsplit("-any.pkg", 1)[0] for name in lock}
    with tarfile.open(root / "build" / "deps" / "ucrt64.files") as db:
        for member in db:
            package = member.name.split("/")[0]
            if package not in pinned or not member.isfile():
                continue
            text = db.extractfile(member).read().decode("utf-8")
            if member.name.endswith("/files"):
                for line in text.splitlines():
                    if line.lower().endswith(".dll"):
                        owners[line.rsplit("/", 1)[-1].lower()] = package
            elif member.name.endswith("/desc"):
                match = re.search(r"%LICENSE%\n(.+?)\n\n", text + "\n\n", re.S)
                licenses[package] = match[1].replace("\n", " AND ") if match else "unknown"
    return owners, licenses


def stage(dest, qt, compiler):
    app = dest / "build" / "integrated"
    qml = dest / "experiments" / "integrated"
    app.mkdir(parents=True)
    qml.mkdir(parents=True)
    source = root / "experiments" / "integrated"
    shutil.copy2(root / "build" / "integrated" / "studio.exe", app)
    shutil.copy2(source / "Studio.qml", qml)
    shutil.copy2(source / "mix.hlsl", qml)
    env = dict(os.environ, PATH=os.pathsep.join(map(str, (qt / "bin", compiler, system))))
    sp.run([str(qt / "bin" / "windeployqt.exe"), "--release", "--no-translations", "--no-compiler-runtime",
            "--qmldir", str(qml), str(app / "studio.exe")], check=True, env=env, stdout=sp.DEVNULL)
    # Resolve everything else from the pinned media stack first. Its GCC runtime
    # is newer than the one Qt was built with and one process loads only one.
    places = [ucrt / "bin", qt / "bin", compiler]
    objdump = compiler / "objdump.exe"
    queue = [p for p in dest.rglob("*") if p.suffix.lower() in (".exe", ".dll")]
    present = {p.name.lower() for p in app.glob("*.dll")}
    missing, crt = defaultdict(list), defaultdict(list)
    while queue:
        path = queue.pop()
        for name in imports(path, objdump):
            low = name.lower()
            if low in ("msvcrt.dll", "ucrtbase.dll") or low.startswith("api-ms-win-crt"):
                crt["msvcrt" if low == "msvcrt.dll" else "ucrt"].append(path.name)
            if low in present or low.startswith(("api-ms-", "ext-ms-")):
                continue
            origin = next((d / name for d in places if (d / name).exists()), None)
            if origin:
                shutil.copy2(origin, app)
                present.add(low)
                queue.append(app / name)
            elif not (system / name).exists():
                missing[name].append(path.name)
    return app, {k: sorted(set(v)) for k, v in missing.items()}, {k: len(set(v)) for k, v in crt.items()}


def inventory(dest, qt):
    owners, licenses = packages()
    rows = []
    for path in sorted(dest.rglob("*")):
        if not path.is_file():
            continue
        name = path.name.lower()
        if name in owners and (ucrt / "bin" / path.name).exists():
            package = owners[name]
            rows.append((path, package, licenses[package]))
        elif (qt / "bin" / path.name).exists() or {"qml", "qtquick"} & {p.lower() for p in path.parts} or \
                path.parent.parent.name == "integrated":
            rows.append((path, "Qt 6.8.1", "LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only"))
        else:
            rows.append((path, "LibreStory or system redistributable", "check"))
    return rows


def launch(app, label, arguments, extra):
    """Run with no developer path. Record the modules and sockets it uses."""
    env = {k: os.environ[k] for k in ("SystemRoot", "SystemDrive", "TEMP", "TMP", "USERPROFILE", "LOCALAPPDATA",
                                      "APPDATA", "ComSpec", "windir") if k in os.environ}
    env.update(PATH=f"{system};{system.parent}", QML_DISABLE_DISK_CACHE="1", **extra)
    start = time.perf_counter()
    with (app / f"{label}.out").open("wb") as out, (app / f"{label}.err").open("wb") as err:
        child = sp.Popen([str(app / "studio.exe"), *arguments], cwd=app, env=env, stdout=out, stderr=err)
        time.sleep(4)
        probe = (f"$p=Get-Process -Id {child.pid}; $p.Modules | ForEach-Object FileName; '--'; "
                 f"@(Get-NetTCPConnection -OwningProcess {child.pid} -ErrorAction SilentlyContinue).Count + "
                 f"@(Get-NetUDPEndpoint -OwningProcess {child.pid} -ErrorAction SilentlyContinue).Count")
        seen = sp.run(["powershell", "-NoProfile", "-Command", "[Console]::OutputEncoding=[Text.Encoding]::UTF8; " + probe],
                      capture_output=True, encoding="utf-8").stdout
        try:
            status = child.wait(timeout=180)
        except sp.TimeoutExpired:
            child.kill()
            status = "timeout"
    modules, _, sockets = seen.partition("--")
    paths = [Path(line.strip()) for line in modules.splitlines() if line.strip()]
    inside = [p for p in paths if p.is_relative_to(app)]
    windows = [p for p in paths if p.is_relative_to(system.parent)]
    other = [str(p) for p in paths if p not in inside and p not in windows]
    logs = sorted(app.glob("swaps-*.csv"), key=lambda p: p.stat().st_mtime)
    swaps = len(list(csv.reader(io.StringIO(logs[-1].read_text())))) - 1 if logs else 0
    result = dict(label=label, status=status, seconds=round(time.perf_counter() - start, 1), swaps=swaps,
                  modules_inside=len(inside), modules_windows=len(windows), modules_elsewhere=other,
                  sockets=sockets.strip(), stdout=(app / f"{label}.out").read_text(errors="replace")[-600:],
                  stderr=(app / f"{label}.err").read_text(errors="replace")[-600:])
    print(json.dumps(result, indent=1))
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("name", help="New directory below build/package")
    parser.add_argument("--qt", type=Path, default=Path(r"C:\Qt\6.8.1\mingw_64"))
    parser.add_argument("--compiler", type=Path, default=Path(r"C:\Qt\Tools\mingw1310_64\bin"))
    parser.add_argument("--gpu", default="nvidia-half")
    options = parser.parse_args()
    dest = root / "build" / "package" / options.name / "Libre Story \u00e9"
    dest.mkdir(parents=True)
    app, missing, crt = stage(dest, options.qt, options.compiler)
    rows = inventory(dest, options.qt)
    by = defaultdict(lambda: [0, 0, ""])
    for path, package, license in rows:
        by[package][0] += 1
        by[package][1] += path.stat().st_size
        by[package][2] = license
    total = sum(p.stat().st_size for p, *_ in rows)
    print(f"files={len(rows)} bytes={total} missing={missing} crt_users={crt}")
    for package, (count, size, license) in sorted(by.items(), key=lambda item: -item[1][1]):
        print(f"{size/1048576:9.2f} MiB {count:4d} {package} | {license}")
    for name in ("A.mp4", "B.mp4", "A-proxy.mp4", "B-proxy.mp4"):
        shutil.copy2(root / "build" / "integrated" / name, app)
    runs = [launch(app, "gpu", [options.gpu, "12", "16", "0", "warm"], {"QSG_RHI_BACKEND": "d3d11"}),
            launch(app, "cpu", ["three-proxy", "12", "16"], {"QT_QUICK_BACKEND": "software"})]
    record = dict(files=len(rows), bytes=total, missing=missing, crt_users=crt, runs=runs,
                  packages={k: dict(files=v[0], bytes=v[1], license=v[2]) for k, v in by.items()})
    (dest.parent / "record.json").write_text(json.dumps(record, indent=1), encoding="utf-8")
    ok = not missing and all(r["status"] == 0 and r["swaps"] > 0 and not r["modules_elsewhere"] for r in runs)
    print("PACKAGE", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
