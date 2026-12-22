# SPDX-License-Identifier: GPL-3.0-only
"""Compare persistent C++ decoding at two GOP lengths and two thread counts."""
import json
from pathlib import Path
import statistics
import subprocess
import os

ROOT = Path("build/seek").resolve()
SDK = Path("build/deps/ucrt64").resolve()


def main():
    ROOT.mkdir(exist_ok=True, parents=True)
    exe = ROOT / "seek.exe"
    subprocess.run(["g++", "-std=c++20", "-O3", "-Wall", "-Wextra", "experiments/seek.cpp",
                    "-I" + str(SDK/"include"), "-L" + str(SDK/"lib"), "-lavformat", "-lavcodec",
                    "-lavutil", "-o", str(exe)], check=True)
    env = dict(os.environ, PATH=str(SDK/"bin") + os.pathsep + os.environ["PATH"])
    results = {}
    for gop in (12, 60):
        media = ROOT / f"gop{gop}.mp4"
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i",
                        "testsrc2=s=1920x1080:r=30:d=6", "-c:v", "libx264",
                        "-g", str(gop), "-sc_threshold", "0", "-bf", "3", "-crf", "18",
                        "-preset", "veryfast", str(media)], check=True, timeout=60)
        output = subprocess.check_output(["ffmpeg", "-v", "error", "-i", str(media),
                                         "-vf", "extractplanes=y", "-f", "framehash",
                                         "-hash", "sha256", "-"], text=True, timeout=60)
        reference = [s.rsplit(",", 1)[1].strip() for s in output.splitlines() if not s.startswith("#")]
        assert len(reference) == 180
        for threads in ((1,4) if gop == 12 else (4,1)):
            data = subprocess.check_output([exe, media, str(threads)], env=env, text=True, timeout=120)
            rows = []
            for line in data.splitlines():
                index, decoded, duration, digest = line.split(",")
                assert digest == reference[int(index)], (gop, threads, index)
                rows.append([int(index), int(decoded), float(duration)])
            assert len(rows) == 205 and len({row[0] for row in rows}) == 180
            rows = rows[5:]
            times = sorted(row[2] for row in rows)
            key = f"gop{gop}_threads{threads}"
            print(key, "median/p95 ms", statistics.median(times), times[189],
                  "mean decoded", statistics.mean(row[1] for row in rows))
            results[key] = rows
    (ROOT/"results.json").write_text(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
