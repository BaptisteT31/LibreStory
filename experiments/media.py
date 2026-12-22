# SPDX-License-Identifier: GPL-3.0-only
"""Compare three Windows command-line renderers on a synthetic, indexed AV cut."""
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import time
import numpy as np

OUT = Path("build/media").resolve()
DEPS = Path("build/deps").resolve()
sys.path.insert(0, str(DEPS / "python"))
from gstreamer_libs import gstreamer_env
import av

RATE = 25
SAMPLES = 48000 // RATE
FF = DEPS / "ucrt64/bin/ffmpeg.exe"


def execute(cmd, env=None, log=None):
    before = time.perf_counter_ns()
    proc = subprocess.run(cmd, env=env, cwd=OUT, capture_output=True, timeout=40)
    elapsed = (time.perf_counter_ns()-before)/1e6
    if log:
        (OUT / log).write_bytes(proc.stderr + proc.stdout)
    if proc.returncode:
        raise RuntimeError(proc.stderr.decode(errors="replace")[-900:])
    return elapsed, proc.stdout


def synthetic():
    # Embed the absolute frame number in seven luminance blocks.
    frames = np.zeros((100, 360, 640), dtype=np.uint8)
    frames[:] = 32 + np.arange(100, dtype=np.uint8)[:, None, None] * 2
    for bit in range(7):
        frames[:, 0:80, bit*80:(bit+1)*80] = (
            16 + 220 * ((np.arange(100) >> bit) & 1))[:, None, None]
    frames[:, 160:220, :] = (np.arange(640)[None, None, :] +
                              5*np.arange(100)[:, None, None]) % 256
    frames.tofile(OUT / "pattern.gray")
    noise = np.random.default_rng(42).integers(-8000, 8001, (100*SAMPLES, 2), dtype=np.int16)
    noise.tofile(OUT / "audio.pcm")
    execute([FF, "-v", "error", "-y", "-f", "rawvideo", "-pixel_format", "gray",
             "-video_size", "640x360", "-framerate", "25", "-i", "pattern.gray",
             "-f", "s16le", "-ar", "48000", "-ac", "2", "-i", "audio.pcm",
             "-c:v", "mjpeg", "-pix_fmt", "yuvj420p", "-q:v", "3", "-c:a", "pcm_s16le", "source.avi"])
    (OUT / "profile").write_text("description=Trial\nframe_rate_num=25\nframe_rate_den=1\n"
        "width=640\nheight=360\nprogressive=1\nsample_aspect_num=1\nsample_aspect_den=1\n"
        "display_aspect_num=16\ndisplay_aspect_den=9\ncolorspace=709\n")
    return noise


def engines(overlap):
    mlt = os.environ.copy()
    mlt["MLT_REPOSITORY"] = str(DEPS / "ucrt64/lib/mlt")
    mlt["MLT_DATA"] = str(DEPS / "ucrt64/share/mlt")
    ges, paths = gstreamer_env()
    ges["GST_REGISTRY"] = str(OUT / "gst-registry.bin")
    ges["GST_REGISTRY_1_0"] = ges["GST_REGISTRY"]
    ges["GST_DEBUG_NO_COLOR"] = "1"
    ges["GST_PLUGIN_FEATURE_RANK"] = "d3d11jpegdec:NONE,nvjpegdec:NONE"
    cut = "[0:v][0:a][1:v][1:a]concat=n=2:v=1:a=1[v][a]"
    fade = ("[0:v][1:v]xfade=transition=fade:duration=0.4:offset=0.6[v];"
            "[0:a][1:a]acrossfade=d=0.4[a]")
    mix = ["-mix", "10", "-mixer", "luma", "-mixer", "mix:-1"] if overlap else []
    return {
        "ffmpeg": ([FF, "-nostdin", "-v", "error", "-y", "-ss", "0.4", "-t", "1",
                    "-i", "source.avi", "-ss", "2.4", "-t", "1", "-i", "source.avi",
                    "-filter_complex", fade if overlap else cut, "-map", "[v]", "-map", "[a]",
                    "-c:v", "mjpeg", "-pix_fmt", "yuvj420p", "-q:v", "3", "-c:a", "pcm_s16le"], None),
        "mlt": ([DEPS / "ucrt64/bin/melt.exe", "-silent", "-profile", str(OUT / "profile"),
                 "source.avi", "in=10", "out=34", "source.avi", "in=60", "out=84", *mix,
                 "-consumer", "avformat:OUTPUT", "vcodec=mjpeg", "acodec=pcm_s16le",
                 "pix_fmt=yuvj420p", "qscale=3", "ar=48000", "channels=2", "real_time=-1"], mlt),
        "ges": ([shutil.which("ges-launch-1.0.exe", path=paths),
                 "--video-caps=video/x-raw,width=640,height=360,framerate=25/1",
                 "--audio-caps=audio/x-raw,rate=48000,channels=2", "-o", "URI",
                 "-f", "video/x-msvideo:image/jpeg:audio/x-raw,format=S16LE",
                 "+clip", "source.avi", "inpoint=0.4", "duration=1.0",
                 "+clip", "source.avi", "inpoint=2.4", "duration=1.0",
                 "start=0.6" if overlap else "start=1.0"], ges),
    }


def identify(image):
    return sum(int(image[20:60, i*80+20:i*80+60].mean() > 128) << i for i in range(7))


def verify(path, noise, overlap):
    with av.open(str(path)) as container:
        frames = [f.to_ndarray(format="gray") for f in container.decode(video=0)]
    ids = [identify(f) for f in frames]
    assert frames[0].shape == (360, 640)
    _, pcm = execute([FF, "-v", "error", "-i", path, "-map", "0:a", "-f", "s16le", "-"])
    audio = np.frombuffer(pcm, "<i2").reshape(-1, 2)
    n = 15 if overlap else 25
    expected = 40 if overlap else 50
    # Compare unmixed sections at their absolute output positions, not just durations.
    target = np.concatenate((noise[10*SAMPLES:(10+n)*SAMPLES],
                             noise[(85-n)*SAMPLES:85*SAMPLES]))
    actual = np.concatenate((audio[:n*SAMPLES], audio[(expected-n)*SAMPLES:expected*SAMPLES]))
    err = None if actual.shape != target.shape else int(np.max(np.abs(actual.astype(int)-target)))
    valid = (ids[:n] == list(range(10, 10+n)) and ids[expected-n:expected] == list(range(85-n,85)))
    levels = [round(float(f[100:120].mean()), 1) for f in frames[15:25]] if overlap else []
    return dict(frames=len(ids), ids=ids, sample_frames=len(audio), unmixed_ids=valid,
                unmixed_max_pcm_error=err, transition_levels=levels,
                count_ok=len(ids) == expected and len(audio) == expected*SAMPLES)


def seek_probe():
    times = []
    with av.open(str(OUT / "source.avi")) as c:
        stream = c.streams.video[0]
        for j in range(205):
            target = (j * 47 + 3) % 100
            start = time.perf_counter_ns()
            c.seek(int(target / RATE / float(stream.time_base) + .5), stream=stream)
            frame = next(f for f in c.decode(stream) if f.time >= target / RATE - 1e-7)
            img = frame.to_ndarray(format="gray")
            dt = (time.perf_counter_ns()-start)/1e6
            assert identify(img) == target
            if j >= 5:
                times.append(dt)
    print("PyAV seeks", statistics.median(times), sorted(times)[189])
    return times


def diagnose_ges(noise):
    results = {}
    for mode in ("no-mix", "integer"):
        for ext in ("avi", "mkv"):
            key = mode + "-" + ext
            args, env = engines(False)["ges"]
            path = OUT / (key + "." + ext)
            path.unlink(missing_ok=True)
            cmd = [str(x).replace("URI", path.as_uri()) for x in args]
            if ext == "mkv":
                cmd = [x.replace("video/x-msvideo", "video/x-matroska") for x in cmd]
            if mode == "no-mix":
                cmd.insert(1, "--disable-mixing")
            else:
                # Integer timestamps in the GES timeline description are nanoseconds.
                ns = {"inpoint=0.4": "inpoint=400000000", "inpoint=2.4": "inpoint=2400000000",
                      "duration=1.0": "duration=1000000000", "start=1.0": "start=1000000000"}
                cmd = [ns.get(x, x) for x in cmd]
            execute(cmd, env, key + ".log")
            results[key] = verify(path, noise, False)
    return results


def main():
    OUT.mkdir(exist_ok=True, parents=True)
    noise = synthetic()
    results = dict(pyav_seek_ms=seek_probe())
    for scenario in ("cuts", "fade"):
        overlap = scenario == "fade"
        tools = engines(overlap)
        data = results[scenario] = {k: {"ms": []} for k in tools}
        for rep in range(7):
            keys = list(tools)
            for key in keys[rep % 3:] + keys[:rep % 3]:
                row = data[key]
                if "error" in row:
                    continue
                args, env = tools[key]
                path = OUT / (scenario + "-" + key + ".avi")
                path.unlink(missing_ok=True)
                cmd = [str(x).replace("OUTPUT", path.name).replace("URI", path.as_uri()) for x in args]
                if key == "ffmpeg":
                    cmd.append(path.name)
                try:
                    ms, _ = execute(cmd, env, path.stem + ".log")
                    check = verify(path, noise, overlap)
                    if "check" in row and check != row["check"]:
                        row["variation"] = True
                    row["check"] = check
                    if rep:
                        row["ms"].append(ms)
                except (RuntimeError, ValueError, OSError, subprocess.TimeoutExpired) as e:
                    row["error"] = str(e)
        for key, row in data.items():
            if row["ms"]:
                row["median_ms"] = statistics.median(row["ms"])
            print(scenario, key, row)
        (OUT / "results.json").write_text(json.dumps(results, indent=2))
    if "check" in results["cuts"]["ges"] and not results["cuts"]["ges"]["check"]["count_ok"]:
        results["ges_diagnostics"] = diagnose_ges(noise)
        (OUT / "results.json").write_text(json.dumps(results, indent=2))
    for key, row in results["cuts"].items():
        check = row.get("check", {})
        passed = (check.get("count_ok") and check["unmixed_ids"]
                  and check["unmixed_max_pcm_error"] == 0 and not row.get("variation")
                  and not row.get("error"))
        print(key, "PASS" if passed else "FAIL", "strict cut comparison")


if __name__ == "__main__":
    main()
