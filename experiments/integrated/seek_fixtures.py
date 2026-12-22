# SPDX-License-Identifier: GPL-3.0-only
"""Generate synthetic inputs for seek recovery. Existing outputs are reused.

LONG   3 min 1080p30 HEVC, 300-frame GOPs, three B-frames, late targets
OPEN   open-GOP HEVC Main10, so leading pictures present before their keyframe
OPENTS the same stream in MPEG-TS, which has no container index
VFR    H.264 with unequal frame durations, a gap and a nonzero origin
TRIM   the same clock stream-copied from 2 s, so an edit list discards the first
       pictures and their packets carry negative timestamps
RAW    an elementary stream without timestamps. Opening it must fail clearly
"""
import json
from pathlib import Path
import subprocess as sp

out = Path(__file__).resolve().parents[2] / "build" / "integrated"

# Tick pattern in milliseconds: 20 and 47 ms durations, then a 1.5 s gap.
CLOCK = "settb=1/1000,setpts='(floor(N/2)*67+mod(N,2)*20+gte(N,150)*1500)/1000/TB'"


def make(name, *args):
    dest = out / name
    if not dest.exists():
        temp = dest.with_name(dest.stem + ".part" + dest.suffix)
        sp.run(["ffmpeg", "-v", "error", "-y", *args, str(temp)], check=True)
        temp.replace(dest)
    probe = json.loads(sp.check_output([
        "ffprobe", "-v", "error", "-select_streams", "v", "-count_packets", "-show_entries",
        "stream=codec_name,pix_fmt,width,height,time_base,start_time,avg_frame_rate,has_b_frames,nb_read_packets",
        "-of", "json", str(dest)]))
    print(name, probe["streams"][0], dest.stat().st_size, flush=True)


def source(size, frames, rate=30):
    return ["-f", "lavfi", "-i", f"testsrc2=size={size}:rate={rate}", "-an", "-frames:v", str(frames)]


if __name__ == "__main__":
    make("LONG.mp4", *source("1920x1080", 5400), "-c:v", "hevc_nvenc", "-preset", "p4", "-g", "300",
         "-bf", "3", "-b:v", "8M", "-no-scenecut", "1", "-pix_fmt", "yuv420p", "-video_track_timescale", "30000")
    make("OPEN.mp4", *source("1280x720", 480), "-c:v", "libx265", "-preset", "fast", "-pix_fmt", "yuv420p10le",
         "-x265-params", "keyint=60:min-keyint=60:scenecut=0:open-gop=1:bframes=4:log-level=error",
         "-video_track_timescale", "30000")
    make("OPENTS.ts", "-i", str(out / "OPEN.mp4"), "-c", "copy")
    irregular = ["-vf", CLOCK, "-fps_mode", "passthrough", "-enc_time_base", "1:1000",
                 "-c:v", "libx264", "-preset", "veryfast", "-g", "48", "-bf", "3", "-pix_fmt", "yuv420p"]
    make("VFR.mkv", *source("1280x720", 300), *irregular, "-output_ts_offset", "1.25")
    make("TRIM.mp4", "-ss", "3.25", "-i", str(out / "VFR.mkv"), "-c", "copy")
    make("RAW.h264", *source("640x360", 60), "-c:v", "libx264", "-bf", "3", "-f", "h264")
