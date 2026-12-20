# Reproduce the LibreStory trials

These are isolated experiments. Run from the repository root in an interactive Windows x64 PowerShell session with several GiB free. Use a fresh checkout for each recorded pass. Generated files under `build/` are disposable and some filenames are overwritten on rerun. Raw logs can contain local paths. Never publish the runtime tree as an application.

## Environment

The recorded session used Python 3.14.3, Qt 6.8.1 MinGW, GCC 13.1.0, Rust 1.100.1 stable MSVC with Visual Studio build tools, FFmpeg and ffprobe 8.0.1 full on PATH. The Python scripts assume assertions are enabled. Python 3.14 provides zstd support for the pinned package set. The simple timing oracle alone requires Python 3.10+.

```powershell
python -m venv .venv
.\.venv\Scripts\Activate.ps1
python -m pip install --only-binary=:all: numpy==2.4.4 psutil==7.2.2
$env:PATH = "C:\Qt\Tools\mingw1310_64\bin;" + $env:PATH
python -B experiments/timebase.py
python -B experiments/edit.py
python -B experiments/storage.py
```

The edit runner builds both DLLs and checks each forward and inverse batch against an independent Python model. The DLL boundary is for trusted fixture data only. The storage script intentionally terminates child processes inside temporary projects.

## Media prerequisites

The following commands download local test dependencies. Review package terms before using third-party codecs. [MSYS2 MLT](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-mlt) and FFmpeg are extracted into `build/deps/ucrt64` from versioned archives. The [lock file](msys2.lock.json) records SHA-256 values from the MSYS2 package index. If a pinned archive expires, retrieve the matching archived package and verify its digest. Do not silently substitute a newer build. The preparation tool verifies all packages before extraction and refuses to overwrite a runtime.

```powershell
python -B experiments/prepare_media.py
python -B experiments/prepare_media.py --verify-only
python -m pip install --only-binary=:all: --target build/deps/python av==19.1.0 gstreamer-cli==1.28.10 gstreamer-libs==1.28.10 gstreamer-plugins==1.28.10 gstreamer-plugins-restricted==1.28.10 gstreamer-plugins-gpl==1.28.10 gstreamer-plugins-gpl-restricted==1.28.10
python -B experiments/media.py
python -B experiments/long_plan.py
python -B experiments/seek.py
```

The CLI comparison invokes the actual executable for each engine. See the [GES CLI](https://origin.gstreamer.freedesktop.org/documentation/tools/ges-launch.html), [MLT consumer](https://mltframework.org/plugins/ConsumerAvformat/) and [FFmpeg filters](https://ffmpeg.org/ffmpeg-filters.html). The comparison reports each strict cut verdict explicitly. A completed run can include an engine failure. The long plan consumes the generated input of the media trial. Its hash check uses the separate FFmpeg installation on PATH. The seek trial builds a native decoder, generates two independent H.264 fixtures and verifies luma hashes against sequential decoding.

## Devices, viewport and deployment

```powershell
python -B experiments/devices.py
.\experiments\viewport.ps1
.\experiments\package.ps1
```

The hardware experiment tries optional accelerators and records failures alongside successful paths. It produces the required `build/devices/sdr.mp4` fixture. Both PowerShell scripts accept `-Qt` and `-Compiler` for nondefault Qt and MinGW paths. Use a separate PowerShell session for packaging because it intentionally limits the child environment. The viewport script compiles a C++ host and opens three automatically closing windows. Let each finish in the foreground. An occluded or hidden window may not receive presentation callbacks. The packaging script stages the Qt runtime and a local copy of FFmpeg, then renders 1,000 updates with a restricted PATH. It requires a fresh `build/stage` directory.

## Evidence map

| Path under build | Evidence |
|---|---|
| edits/results.json | Per-batch forward and inverse duration, isolated process peak, binding cost, compiler and output size |
| storage/results.json | Creation, transaction, close and reopen samples plus abrupt-exit checks |
| media/results.json | Raw seek and render times, frame IDs, PCM errors, diagnostic variants and per-engine status |
| media/long.json | Plan and export sizes, output duration in frames, sample count and audio digest |
| seek/results.json | Frame index, decoded frames and elapsed milliseconds for each seek |
| devices/results.json | CPU and hardware decode hashes, transcode timing, stream probes and PSNR |
| viewport/*.csv, *.txt, *.png | Update latency, decoded frame count, renderer and capture |
| package.json, stage/staged.* | Deployment manifest, smoke-test timings and screenshot |

Record power profile, concurrent applications and display refresh for further comparisons. Do not use CI virtual graphics as evidence for physical drivers. The [results and scope](../docs/TRIALS.md) describe what each measurement actually covers.
