# SPDX-License-Identifier: GPL-3.0-only
"""Windows decode/readback and encoder probes. All inputs are generated."""
import json
from pathlib import Path
import statistics
import subprocess
import time

OUT = Path("build/devices")
BASE = ["ffmpeg", "-nostdin", "-v", "error", "-y"]


def run(cmd):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=100, cwd=OUT)
    if p.returncode:
        raise RuntimeError(p.stderr.decode(errors="replace")[-600:])
    return p.stdout


def main():
    OUT.mkdir(exist_ok=True, parents=True)
    results = {}
    for fmt, codec, pix, frames in [("sdr", "libx264", "yuv420p", 180),
                                     ("main10", "libx265", "yuv420p10le", 60)]:
        src = fmt + ".mp4"
        run(BASE + ["-f", "lavfi", "-i", "testsrc2=s=1920x1080:r=30",
                    "-frames:v", str(frames), "-pix_fmt", pix, "-c:v", codec,
                    "-preset", "ultrafast", "-g", "30", "-crf", "18", src])
        records = results[fmt] = {}
        cmds = {}
        for backend in ("cpu", "d3d11va", "cuda"):
            pixel_format = "d3d11" if backend == "d3d11va" else backend
            args = [] if backend == "cpu" else ["-hwaccel", backend, "-hwaccel_output_format", pixel_format]
            base = BASE + args + ["-i", src, "-an"]
            raw = base + ([] if not args else ["-vf", "hwdownload,format=" +
                      ("nv12" if fmt == "sdr" else "p010le")])
            try:
                digest = run(raw + ["-pix_fmt", pix, "-f", "hash", "-"]).decode().strip()
                if backend == "cpu":
                    reference = digest
                records[backend] = {"raw_digest": digest, "equals_cpu": digest == reference}
                # Include the same conversion to planar CPU frames as the hash probe.
                cmds[backend] = raw + ["-pix_fmt", pix, "-f", "null", "-"]
            except RuntimeError as err:
                if backend == "cpu":
                    raise
                records[backend] = {"error": str(err)}
        if fmt == "sdr":
            for encoder, params in {
                "libx264": ["-preset", "veryfast"],
                "h264_nvenc": ["-preset", "p4"],
                "h264_qsv": ["-preset", "medium"],
                "h264_amf": [],
            }.items():
                cmds[encoder] = BASE + ["-i", src, "-an", "-c:v", encoder, *params,
                                        "-b:v", "8M", "-g", "30", encoder + ".mp4"]
            for backend in ("cuda", "d3d11va"):
                cmds[backend + "_nvenc"] = BASE + [
                    "-hwaccel", backend, "-hwaccel_output_format", "d3d11" if backend == "d3d11va" else backend, "-i", src,
                    "-an", "-c:v", "h264_nvenc", "-preset", "p4", "-b:v", "8M", "-g", "30",
                    backend + "_nvenc.mp4"]
            cmds["d3d11_nvidia_nvenc"] = BASE + [
                "-init_hw_device", "d3d11va=nv:,vendor_id=0x10de", "-hwaccel", "d3d11va",
                "-hwaccel_device", "nv", "-hwaccel_output_format", "d3d11", "-i", src,
                "-an", "-c:v", "h264_nvenc", "-preset", "p4", "-b:v", "8M", "-g", "30",
                "d3d11_nvidia_nvenc.mp4"]
        for rep in range(6):
            order = list(cmds)
            for name in order[rep % len(order):] + order[:rep % len(order)]:
                dst = records.setdefault(name, {"times_ms": []})
                if "error" in dst:
                    continue
                try:
                    start = time.perf_counter_ns()
                    run(cmds[name])
                    duration = (time.perf_counter_ns()-start)/1e6
                    if rep:
                        dst.setdefault("times_ms", []).append(duration)
                except RuntimeError as err:
                    dst["error"] = str(err)
        for name, result in records.items():
            if "error" in result:
                print(fmt, name, result["error"][:170], flush=True)
                continue
            result["median_ms"] = statistics.median(result["times_ms"])
            if cmds[name][-1].endswith(".mp4"):
                dest = cmds[name][-1]
                meta = json.loads(run(["ffprobe", "-v", "error", "-count_frames", "-of", "json",
                                      "-show_entries", "stream=nb_read_frames,width,height,duration", dest]))
                stream = meta["streams"][0]
                assert int(stream["nb_read_frames"]) == frames
                assert (stream["width"], stream["height"]) == (1920,1080)
                run(BASE + ["-i", src, "-i", dest, "-lavfi",
                            "psnr=stats_file=psnr.txt", "-f", "null", "-"])
                mse = [float(line.split("mse_avg:")[1].split()[0])
                       for line in (OUT / "psnr.txt").read_text().splitlines()]
                import math
                result.update(bytes=(OUT/dest).stat().st_size,
                              psnr_db=10*math.log10(255**2/statistics.mean(mse)), stream=stream)
            print(fmt, name, {k:v for k,v in result.items() if k not in ("times_ms","raw_digest")}, flush=True)
        (OUT / "results.json").write_text(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
