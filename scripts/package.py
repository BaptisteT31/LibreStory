# SPDX-License-Identifier: GPL-3.0-only
"""Copy the built editor and all it needs into one folder that starts on its own.

    python -B scripts/package.py [--output FOLDER] [--qt FOLDER] [--compiler FOLDER]

The result is for your own computers. It is not a release: the corresponding source,
the review of the codec patents and a signature are still missing.
See docs/LICENSE_ANALYSIS.md.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WINDOWS = Path(os.environ.get("SystemRoot", r"C:\Windows"))
MANIFEST = "files.sha256"
README = """LibreStory, portable folder

Start librestory.exe. The folder can be moved or copied as a whole.
Projects and recordings stay where you put them. The settings are in
%APPDATA%\\LibreStory. To remove the program, delete this folder.

This copy is for your own computers. Do not pass it on: it is not a release.
LibreStory is under the GNU GPL version 3, in licenses/LibreStory.txt.
The folder licenses has the terms of the libraries.
"""

MODEL = """Parakeet TDT 0.6B v3 by NVIDIA, https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3
License: CC BY 4.0, https://creativecommons.org/licenses/by/4.0/
Changed by ggml-org to 8 bits for whisper.cpp, https://huggingface.co/ggml-org/parakeet-GGUF
"""


def imports(path, compiler):
    text = subprocess.run([compiler / "objdump.exe", "-p", path], capture_output=True, text=True, errors="replace", check=True).stdout
    return re.findall(r"DLL Name: (\S+)", text)


def binaries(folder):
    return [path for path in folder.rglob("*") if path.suffix.lower() in (".exe", ".dll")]


def missing(folder, compiler):
    """DLLs that neither the folder nor Windows has."""
    own = {path.name.lower() for path in folder.glob("*.dll")}
    result = set()
    for path in binaries(folder):
        for name in imports(path, compiler):
            low = name.lower()
            if low not in own and not low.startswith(("api-ms-", "ext-ms-")) and not (WINDOWS / "System32" / name).exists():
                result.add(f"{name}, for {path.name}")
    return sorted(result)


def stage(folder, build, qt, compiler):
    vendor = ROOT / "build" / "vendor" / "ffmpeg"
    for name in ("librestory.exe", "librestory-media.exe"):
        shutil.copy2(build / "apps" / "desktop" / name, folder)
    speech = ROOT / "build" / "vendor" / "speech"
    if (build / "apps" / "desktop" / "librestory-speech.exe").exists():
        shutil.copy2(build / "apps" / "desktop" / "librestory-speech.exe", folder)
        for model in (speech / "models").glob("ggml-parakeet-tdt-0.6b-v3-q8_0.bin"):
            (folder / "speech").mkdir()
            try:
                os.link(model, folder / "speech" / model.name) # takes no room
            except OSError:
                shutil.copy2(model, folder / "speech")
            (folder / "speech" / "LICENSE.txt").write_text(MODEL, encoding="utf-8")
    path = os.pathsep.join(map(str, (qt / "bin", compiler, WINDOWS / "System32")))
    subprocess.run([qt / "bin" / "windeployqt.exe", "--release", "--no-translations", "--compiler-runtime", "--no-opengl-sw",
                    "--skip-plugin-types", "generic,networkinformation,qmltooling,tls",
                    "--qmldir", ROOT / "apps" / "desktop", folder / "librestory.exe"],
                   env=dict(os.environ, PATH=path), stdout=subprocess.DEVNULL, check=True)
    needed = {name.lower() for name in imports(folder / "librestory.exe", compiler)}
    while needed:
        name = needed.pop()
        source = vendor / "bin" / name
        if source.exists() and not (folder / name).exists():
            shutil.copy2(source, folder)
            needed |= {other.lower() for other in imports(source, compiler)}
    licenses = folder / "licenses"
    licenses.mkdir()
    shutil.copy2(ROOT / "LICENSE", licenses / "LibreStory.txt")
    shutil.copy2(vendor / "COPYING.LGPLv2.1", licenses / "FFmpeg.txt")
    shutil.copy2(vendor / "configuration.txt", licenses / "FFmpeg-configuration.txt")
    if (folder / "librestory-speech.exe").exists():
        shutil.copy2(speech / "install" / "LICENSE", licenses / "whisper.cpp.txt")
    shutil.copy2(qt.parents[1] / "Licenses" / "LICENSE", licenses / "Qt.txt")
    for part in ("gcc", "mingw-w64", "winpthreads"):
        shutil.copytree(compiler.parent / "licenses" / part, licenses / part)
    (folder / "README.txt").write_text(README, encoding="utf-8")


def project(folder):
    """A project that shows one gray picture, see docs/PROJECT_FORMAT.md."""
    part = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    (folder / "gray.png").write_bytes(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", 64, 36, 8, 0, 0, 0, 0)) +
                                      part(b"IDAT", zlib.compress((b"\0" + b"\x80" * 64) * 36)) + part(b"IEND", b""))
    clip = {"id": 3, "link": 0, "asset": 1, "start": 0, "end": 125, "in": [0, 1], "speed": [1, 1], "reversed": False}
    text = json.dumps({"schema": 6, "revision": 1, "nextId": 4, "rate": [25, 1], "sampleRate": 48000, "canvas": [64, 36],
                       "assets": [{"id": 1, "start": [0, 1], "end": [86400, 1], "file": "gray.png", "stream": 0}],
                       "tracks": [{"id": 2, "kind": "video", "locked": False, "muted": False, "solo": False, "clips": [clip]}]})[:-1]
    crc = 2**64 - 1 # CRC-64/XZ
    for byte in text.encode():
        crc ^= byte
        for _ in range(8):
            crc = crc >> 1 ^ (0xC96C5795D7870F42 if crc & 1 else 0)
    (folder / "project.json").write_bytes(f'{text},\n"checksum":"{crc ^ 2**64 - 1:016x}"}}\n'.encode())


def try_out(folder):
    """Show a picture without any developer tool on the path. Every module has to come from the folder or Windows."""
    kept = ("SystemRoot", "SystemDrive", "windir", "TEMP", "TMP", "USERPROFILE", "LOCALAPPDATA", "ComSpec")
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as settings:
        project(Path(settings))
        environment = {name: os.environ[name] for name in kept if name in os.environ}
        environment.update(PATH=f"{WINDOWS / 'System32'};{WINDOWS}", QT_FORCE_STDERR_LOGGING="1")
        program = subprocess.Popen([folder / "librestory.exe", "--settings", settings, settings], cwd=settings, env=environment, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            time.sleep(5)
            if program.poll() is not None:
                return [f"The program ended with {program.returncode}: {program.stderr.read().decode(errors='replace')}"]
            query = (f"[Console]::OutputEncoding = [Text.Encoding]::UTF8; $p = Get-Process -Id {program.pid}; "
                     "'window ' + $p.MainWindowTitle; "
                     f"@(Get-CimInstance Win32_Process -Filter 'ParentProcessId = {program.pid}' | Where-Object Name -eq 'librestory-media.exe').Count; "
                     "$p.Modules | ForEach-Object FileName")
            window, readers, *modules = subprocess.run(["powershell", "-NoProfile", "-Command", query], capture_output=True, encoding="utf-8", check=True).stdout.splitlines()
        finally:
            program.kill()
            said = program.communicate()[1].decode(errors="replace").split("\n")
        apart = (Path(settings) / "LibreStory" / "LibreStory.ini").exists()
    problems = [line.strip() for line in said if ".qml:" in line]
    if not apart: # the project of this trial would push a real one off the first page
        problems.append("The trial used the settings of the user")
    if "LibreStory" not in window:
        problems.append(f"No window, only: {window}")
    if readers == "0":
        problems.append("The media process does not run")
    if not modules:
        problems.append("The modules could not be listed")
    allowed = [folder.resolve(), WINDOWS.resolve()]
    return problems + [f"{name} is from elsewhere" for name in modules if not any(Path(name).resolve().is_relative_to(place) for place in allowed)]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--output", type=Path, default=ROOT / "build" / "package" / "LibreStory")
    parser.add_argument("--build", type=Path, default=ROOT / "build" / "release")
    parser.add_argument("--qt", type=Path, default=Path(r"C:\Qt\6.8.1\mingw_64"))
    parser.add_argument("--compiler", type=Path, default=Path(r"C:\Qt\Tools\mingw1310_64\bin"))
    options = parser.parse_args()
    output = options.output.resolve()
    if output.exists() and any(output.iterdir()) and not (output / MANIFEST).exists():
        sys.exit(f"{output} holds something else. Choose an empty folder")
    output.parent.mkdir(parents=True, exist_ok=True)
    fresh = Path(tempfile.mkdtemp(prefix="LibreStory-", dir=output.parent))
    try:
        stage(fresh, options.build.resolve(), options.qt, options.compiler)
        problems = [f"Missing {name}" for name in missing(fresh, options.compiler)] or try_out(fresh)
        if problems:
            sys.exit("\n".join(problems))
        files = sorted(path for path in fresh.rglob("*") if path.is_file())
        size = sum(path.stat().st_size for path in files)
        lines = [f"{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.relative_to(fresh).as_posix()}\n" for path in files]
        (fresh / MANIFEST).write_text("".join(lines), encoding="utf-8", newline="\n")
        if output.exists():
            shutil.rmtree(output)
        fresh.rename(output)
    finally:
        shutil.rmtree(fresh, ignore_errors=True)
    # A gap shows English, so it does not stop a package, but a release should have none.
    subprocess.run([sys.executable, "-B", ROOT / "scripts" / "translations.py", "--complete", "--qt", options.qt])
    print(f"{output}\n{len(files)} files, {size / 2**20:.0f} MiB")


if __name__ == "__main__":
    main()
