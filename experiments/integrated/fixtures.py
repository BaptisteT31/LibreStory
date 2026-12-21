# SPDX-License-Identifier: GPL-3.0-only
"""Build disposable synthetic camera originals and proxies in the ignored tree."""
import json
from pathlib import Path
import subprocess as sp

out = Path(__file__).resolve().parents[2] / "build" / "integrated"
out.mkdir(parents=True, exist_ok=True)


def make(name, source, options, codec, width, fmt):
    dest = out / (name + ".mp4")
    temp = out / (name + ".part.mp4")
    if not dest.exists():
        print("Encoding", name, flush=True)
        sp.run(["ffmpeg", "-v", "error", "-y", *source, "-an", "-frames:v", "240",
                *options, "-video_track_timescale", "30000", str(temp)], check=True)
        temp.replace(dest)
    data = sp.check_output(["ffprobe", "-v", "error", "-show_streams", "-of", "json", str(dest)])
    track, = json.loads(data)["streams"]
    for field, expected in dict(codec_name=codec, width=width, height=width*9//16,
                                pix_fmt=fmt, nb_frames="240", avg_frame_rate="30/1").items():
        if track[field] != expected:
            raise ValueError((dest.name, field, track[field], expected))
    print(dest.name, track["profile"], track["has_b_frames"], dest.stat().st_size, flush=True)


if __name__ == "__main__":
    for key, source, encoder, pix, tag in [
        ("A", "mandelbrot=size=1920x1080:rate=30:end_pts=250:end_scale=0.005",
         "hevc_nvenc", "p010le", "hevc"),
        ("B", "testsrc2=size=3840x2160:rate=30", "h264_nvenc", "yuv420p", "h264"),
    ]:
        make(key, ["-f", "lavfi", "-i", source],
             ["-vf", f"scale=3840:2160:flags=bicubic,format={pix}", "-c:v", encoder,
              "-preset", "p4", "-g", "60", "-bf", "3", "-b:v", "35M", "-no-scenecut", "1"],
             tag, 3840, "yuv420p10le" if key == "A" else "yuv420p")
        make(key + "-proxy", ["-i", str(out / (key + ".mp4"))],
             ["-vf", "scale=1280:720:flags=area,format=yuv420p", "-c:v", "libx264",
              "-preset", "veryfast", "-g", "1", "-crf", "16"], "h264", 1280, "yuv420p")
