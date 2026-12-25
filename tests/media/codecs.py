# SPDX-License-Identifier: GPL-3.0-only
"""Check exact pictures and exact sound in real codecs. Needs an ffmpeg program with x264 and x265.

The program makes the inputs and decodes the reference sound. Without it this test is skipped, and the
self-generated files of test_media and test_audio still run.
"""

import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

WIDTH, HEIGHT = 320, 176
COUNT = 300


def picture(value):
    """The same sixteen blocks as fixture.cpp draws."""
    luma = bytearray(b"\x80" * (WIDTH * HEIGHT))
    for bit in range(16):
        level = bytes([235 if value >> bit & 1 else 16]) * 32
        for y in range(32):
            start = (32 + bit // 8 * 64 + y) * WIDTH + 32 + bit % 8 * 32
            luma[start:start + 32] = level
    return bytes(luma) + b"\x80" * (WIDTH * HEIGHT // 2)


CASES = {
    "h264.mp4": ["-c:v", "libx264", "-g", "120", "-bf", "3"],
    "h264-open.mkv": ["-c:v", "libx264", "-g", "60", "-bf", "3", "-x264-params", "open-gop=1"],
    "h264.ts": ["-c:v", "libx264", "-g", "60", "-bf", "3"],
    "hevc-open.mp4": ["-c:v", "libx265", "-pix_fmt", "yuv420p10le",
                      "-x265-params", "keyint=60:min-keyint=60:open-gop=1:bframes=4:log-level=error"],
    "hevc-open.ts": ["-c:v", "libx265", "-x265-params", "keyint=60:min-keyint=60:open-gop=1:bframes=4:log-level=error"],
    "vfr.mkv": ["-vf", "settb=1/1000,setpts='(floor(N/2)*67+mod(N,2)*20+gte(N,150)*1500)/1000/TB'", "-fps_mode",
                "passthrough", "-enc_time_base", "1:1000", "-c:v", "libx264", "-g", "48", "-bf", "3"],
    # Starts one second early. The edit list hides the 30 pictures before zero.
    "trimmed.mp4": ["-c:v", "libx264", "-g", "48", "-bf", "3", "-output_ts_offset", "-1", "-avoid_negative_ts", "disabled"],
}


# Pictures with fine colors, for the conversion on the GPU: format, encoder, matrix, range, rotation and size.
# Sizes that are not a multiple of 16 leave a part of the surface unused. The first one is also cropped at the left and top.
# The last one has its colors at the top left, as is usual for BT.2020.
COLORS = {
    "hd.mp4": ("yuv420p", "libx264", "bt709", "limited", 0, "1282x726"),
    "small.mp4": ("yuv420p", "libx264", "smpte170m", "limited", 90, "322x182"),
    "full.mp4": ("yuv420p", "libx264", "bt709", "full", 180, "642x360"),
    "deep.mp4": ("yuv420p10le", "libx265", "bt709", "limited", 270, "642x362"),
    "deep-full.mp4": ("yuv420p10le", "libx265", "bt709", "full", 0, "642x362"),
    "wide.mp4": ("yuv420p10le", "libx265", "bt2020nc", "limited", 0, "642x362"),
    # HDR, with the transfer function at the end.
    "pq.mp4": ("yuv420p10le", "libx265", "bt2020nc", "limited", 90, "642x362", "smpte2084"),
    "hlg.mp4": ("yuv420p10le", "libx265", "bt2020nc", "limited", 0, "642x362", "arib-std-b67"),
}


# A sound that changes all the time, so a shift cannot go unnoticed.
SOUND = "aevalsrc='0.3*sin(2*PI*t*(200+40*t))+0.05*random(0)|0.3*sin(2*PI*t*(330+25*t))':s={}:d=12"

# Rate, options, then the expected start, length and priming samples that the
# ffmpeg program leaves in its output. The AC-3 decoder fills silence with random
# noise, so its samples can only be compared roughly.
SOUNDS = {
    "aac.mp4": (44100, ["-c:a", "aac", "-aac_pns", "0"], 0, 529200, 0, 1e-4),
    "aac.ts": (48000, ["-c:a", "aac", "-aac_pns", "0"], 67200, 577536, 0, 1e-4),
    "aac.aac": (48000, ["-c:a", "aac", "-aac_pns", "0"], 0, 577536, 0, 1e-4),
    "vbr.mp3": (44100, ["-c:a", "libmp3lame", "-q:a", "4"], 1105, 529200, 0, 1e-4),
    # No table of contents, so timestamps after a seek are only estimates.
    "plain.mp3": (44100, ["-c:a", "libmp3lame", "-q:a", "4", "-write_xing", "0"], 0, 531072, 0, 1e-4),
    "cbr.mp3": (48000, ["-c:a", "libmp3lame", "-b:a", "128k"], 1105, 576000, 0, 1e-4),
    "opus.mkv": (48000, ["-c:a", "libopus"], 0, 576000, 0, 1e-4),
    "opus.ogg": (48000, ["-c:a", "libopus"], 0, 576000, 0, 1e-4),
    "vorbis.mkv": (44100, ["-c:a", "libvorbis"], 128, 529280, 0, 1e-4),
    "vorbis.ogg": (44100, ["-c:a", "libvorbis"], 0, 529200, 0, 1e-4),
    "ac3.mkv": (48000, ["-c:a", "ac3"], 0, 575744, 256, 0.035),
}


def main():
    ffmpeg = shutil.which("ffmpeg")
    encoders = subprocess.run([ffmpeg, "-v", "error", "-encoders"], capture_output=True, text=True).stdout if ffmpeg else ""
    if "libx264" not in encoders or "libx265" not in encoders:
        print("No ffmpeg program with x264 and x265")
        sys.exit(77)
    frames = b"".join(map(picture, range(COUNT)))

    def run(case):
        name, options = case
        path = Path(folder) / name
        subprocess.run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pix_fmt", "yuv420p", "-s", f"{WIDTH}x{HEIGHT}",
                        "-r", "30000/1001", "-i", "-", "-preset", "veryfast", *options, str(path)],
                       input=frames, check=True, timeout=120)
        first = 30 if name == "trimmed.mp4" else 0
        result = subprocess.run([sys.argv[1], str(path), str(COUNT - first), str(first)], capture_output=True, text=True, timeout=200)
        if result.returncode:
            return name, result.returncode, result.stderr.strip()
        # The same file on the first two GPUs. Status 77 means that one cannot do it.
        used = []
        for adapter in "01":
            result = subprocess.run([sys.argv[1], str(path), str(COUNT - first), str(first), adapter],
                                    capture_output=True, text=True, timeout=200)
            if result.returncode not in (0, 77):
                return f"{name} on GPU {adapter}", result.returncode, result.stderr.strip()
            if result.returncode == 0:
                used.append(adapter)
        return f"{name} (GPU: {', '.join(used) or 'none'})", 0, ""

    def colors(case):
        name, (pixels, codec, matrix, scope, rotation, size, *hdr) = case
        path, plain = Path(folder) / f"colors-{name}", Path(folder) / f"plain-{name}"
        subprocess.run([ffmpeg, "-v", "error", "-f", "lavfi", "-i", f"testsrc2=s={size}:r=30:d=1", "-vf",
                        f"noise=alls=20:allf=t,format={pixels}" + "".join(f",setparams=color_trc={one}:color_primaries=bt2020:colorspace={matrix}" for one in hdr), "-c:v", codec, "-crf", "12", "-colorspace", matrix, "-color_range",
                        scope, *(["-x265-params", "log-level=error" + (":chromaloc=2" if matrix == "bt2020nc" else "")] if codec == "libx265" else []), str(plain)], check=True, timeout=120)
        subprocess.run([ffmpeg, "-v", "error", "-display_rotation", str(-rotation), "-i", str(plain), "-c", "copy",
                        *(["-bsf:v", "h264_metadata=crop_left=4:crop_top=6"] if name == "hd.mp4" else []), str(path)],
                       check=True, timeout=120)
        used = []
        for adapter in "01":
            result = subprocess.run([sys.argv[1], str(path), adapter], capture_output=True, text=True, timeout=200)
            if result.returncode not in (0, 77):
                return f"colors of {name} on GPU {adapter}", result.returncode, result.stderr.strip()
            if result.returncode == 0:
                used.append(adapter)
        return f"colors of {name} (GPU: {', '.join(used) or 'none'})", 0, ""

    def listen(case):
        name, (rate, options, *expected) = case
        path = Path(folder) / name
        subprocess.run([ffmpeg, "-v", "error", "-f", "lavfi", "-i", SOUND.format(rate), *options, str(path)],
                       check=True, timeout=120)
        reference = path.with_suffix(path.suffix + ".f32")
        subprocess.run([ffmpeg, "-v", "error", "-i", str(path), "-f", "f32le", str(reference)], check=True, timeout=120)
        result = subprocess.run([sys.argv[2], str(path), str(reference), *map(str, expected)], capture_output=True, text=True, timeout=200)
        return name, result.returncode, result.stderr.strip()

    with tempfile.TemporaryDirectory(prefix="librestory-codecs-") as folder, ThreadPoolExecutor(3) as pool:
        results = list(pool.map(run, CASES.items())) + list(pool.map(colors, COLORS.items())) + list(pool.map(listen, SOUNDS.items()))
    for name, status, message in results:
        print(name, "ok" if status == 0 else f"FAILED {status} {message}")
    sys.exit(any(status for _, status, _ in results))


if __name__ == "__main__":
    main()
