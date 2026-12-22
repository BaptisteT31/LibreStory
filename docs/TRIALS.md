# LibreStory | First comparative trials

**20 December 2026 · Phase 1 · Decision remains open**

Use **C++20, Qt Quick with a bounded set of QML items, and direct FFmpeg libraries** for the next integrated prototype. Keep MLT as a challenger and test SQLite for recovery. No result here justifies a second language boundary on speed alone. Revisit these choices after an integrated playback test.

The [reproduction guide](../experiments/README.md) lists commands and evidence files. These are local Windows measurements on one machine. No CI or remote workers were used.

## Environment and interpretation

Windows 11 x64, Core Ultra 9 class laptop, 32 GiB RAM and an 8 GiB NVIDIA Ada laptop GPU with Intel integrated graphics. Qt 6.8.1, MinGW GCC 13.1.0, Rust 1.100.1 MSVC, Python 3.14.3, NumPy 2.4.4, psutil 7.2.2. FFmpeg 8.0.1 full on PATH for device and reference runs. MSYS2 FFmpeg 9.1 for the matched CLI, native seek and MLT environment, MLT 7.42.0, GES 1.28.10, PyAV 19.1.0. Record results per adapter. These FFmpeg builds have different configurations.

Power state, thermals, desktop scheduling and filesystem caching were not controlled. Reported values describe these fixtures. Comparisons across unrelated rows, extrapolation to long projects and claims about other machines are unwarranted.

## P1 · Linked edits and reversal

| Kernel | Median / p95 forward, µs | Median / p95 inverse, µs | Whole-process peak MiB | Two edits over ctypes, ns |
|---|---:|---:|---:|---:|
| C++20 | 140.6 / 260.1 | 140.5 / 231.1 | 63.54 | 668 |
| Rust | 132.7 / 327.7 | 134.8 / 236.6 | 63.64 | 666 |

Each batch contains **50,000** seeded linked roll/slip operations across 10,000 clips in 12 tracks. Both DLLs work on identical caller-owned contiguous data. Each run compares all 240,000 state bytes to an independent Python result and again after undo. Four warm-ups, 31 measured, alternating order. Invalid index, delta and minimum length cases are checked. The inverse command array takes 1,200,000 bytes.

Median binding and peak values use five fresh child processes per language, including the Python harness and oracle. Peak memory is dominated by that harness. Single warm builds took 0.27 s and 0.21 s, with 36,777 and 115,712 byte DLLs respectively. Artifact size depends on runtime linkage. Neither build time nor this microbenchmark captures lifetime safety, crash isolation, project history integration, indexing or painting. Both implementations passed. Avoid per-edit FFI calls where batching is possible.

## P2 · Media correctness first

| Engine | Two adjacent cuts, median ms | Frames / stereo samples per channel | 10-frame dissolve, median ms | Frames / samples |
|---|---:|---:|---:|---:|
| FFmpeg CLI | 73.3 | 50 / 96,000 | 102.7 | 40 / 76,800 |
| MLT melt | 187.9 | 50 / 96,000 | 190.8 | 40 / 76,800 |
| GES launch | 1,298.8 | 51 / 96,002 | 1,433.8 | 41 / 76,801 |

The generated 640×360 MJPEG/PCM AVI contains binary frame IDs, a moving pattern and seeded stereo samples at 48 kHz. Extract [10,35) and [60,85) at 25 fps. Render either adjacent or overlapped by ten frames. One warm-up, six timed processes per condition, rotating order. Includes startup, discovery, encoding and file IO. Validation is separate. Encoder and color conversion defaults differ. These figures cannot rank persistent engine throughput.

- FFmpeg and MLT reproduced every expected cut ID and the original PCM exactly. Overlap counts and unmixed regions also passed. Measured luminance ramps differed in the transition, so a canonical curve and color policy are still needed.
- The GES path repeated ID 84 and missed the exact audio comparison. Four additional cut runs reproduced 51 frames and 96,002 samples, crossing AVI and Matroska with either disabled mixing or integer nanoseconds. This is a failing fixture for this command path. Root cause in the adapter, plugins or framework is unresolved. The Windows wheel also logged a missing optional GIO proxy module. MLT logged deprecated pixel format warnings. Keep both in the follow-up investigation.
- A persistent PyAV intra-frame lookup found all 200 requested IDs after five warm-ups. Median 0.397 ms and p95 0.595 ms include grayscale conversion. Compare only to the same small intra-frame fixture.

### Beyond command-line limits

A 39,000-byte JSON plan of **10,000** discontinuous one-frame edits produced a 400-second FFV1 grayscale and stereo PCM Matroska file via PyAV. An independent FFmpeg executable verified the exact PCM digest over 19,200,000 stereo sample frames. FFprobe and the barcode oracle checked all 10,000 timestamps and IDs. Final run 3.07 s to render, 1.05 s to verify. This removes the Windows argument-size dependency for this experiment. Only 100 unique source frames are decoded into a bounded fixture cache. It does not simulate 10,000 independent files or full-resolution color processing.

### Native C++ frame-accurate seek

| H.264 GOP | Decoder threads | Median ms | p95 ms | Mean decoded frames returned before and including target |
|---:|---:|---:|---:|---:|
| 12 | 1 | 41.16 | 73.50 | 6.46 |
| 12 | 4 | 14.00 | 22.33 | 6.46 |
| 60 | 1 | 140.78 | 269.12 | 30.40 |
| 60 | 4 | 37.79 | 65.64 | 30.40 |

Two six-second 1080p30 x264 veryfast CRF 18 fixtures, scene-cut insertion disabled, up to three B-frames. The C++ worker keeps one demuxer and decoder open, seeks backward, flushes and decodes to the requested presentation timestamp. Each configuration covers all 180 positions with five warm-ups and 200 measured seeks in the same permuted order. All 800 measured luma-plane hashes matched independent sequential decoding. Timing excludes hashing and display. For the next prototype start with four decoder threads per active source under a global budget. Test short-GOP proxies when scrubbing across long prediction chains.

## P3 · Desktop timeline under concurrent decode

| Viewport | Completion signal | Median, ms | p95, ms | p99, ms |
|---|---|---:|---:|---:|
| Qt Quick QML delegates | queued frameSwapped | 17.48 | 29.62 | 54.19 |
| Qt Quick QQuickPaintedItem | queued frameSwapped | 21.23 | 34.98 | 71.98 |
| Qt Widgets | synchronous repaint return | 2.18 | 13.41 | 52.45 |

The serial rerun excludes an earlier pass overlapping packaging. Each window is 960×540 with 12 tracks, 10,000 synthetic clips, scrolling, stepped zoom, one outstanding request, 30 warm-ups and 1,000 updates. FFmpeg separately decodes a real 1080p30 stream and scales it to 320×180 BGRA over a pipe. The QML variant reuses 18 columns of delegates. Both Quick hosts reported D3D11.

The Widgets endpoint can precede physical presentation. It is not equivalent to [Qt Quick frameSwapped](https://doc.qt.io/qt-6.8/qquickwindow.html#frameSwapped). None measures hardware input-to-photon timing or guarantees display of every video frame. QML wins this Quick comparison, but p99 exceeds the proposed 50 ms target. Recheck with actual mouse input, resize, mixed DPI, native textures, identical completion markers and missed-present counters.

## P4 · Decode and delivery

| Workload | CPU | D3D11VA | CUDA |
|---|---:|---:|---:|
| 180 frames H.264 1080p30, read back to planar 8-bit, ms | 188.5 | 588.4 | 432.4 |
| 60 frames HEVC Main10 1080p30, read back to planar 10-bit, ms | 203.2 | 410.6 | 333.7 |

One warm-up, five timed launches per supported mode, rotating order. All decoded raw hashes matched CPU at their respective bit depths. The fixtures are short, so startup and readback matter. Do not select CPU for sustained playback on this evidence alone.

| Six-second H.264 transcode | Median ms | Output bytes | PSNR dB |
|---|---:|---:|---:|
| CPU decode + x264 veryfast | 726.9 | 6,451,058 | 46.79 |
| CPU decode + NVENC p4 | 779.4 | 6,793,718 | 46.87 |
| CPU decode + QSV medium | 1,684.4 | 6,840,430 | 48.08 |
| CUDA decode + NVENC p4 | 776.9 | 6,793,718 | 46.87 |
| NVIDIA D3D11 decode + NVENC p4 | 967.2 | 6,793,718 | 46.87 |

All completed paths decoded back to 180 frames at 1920×1080. Target 8 Mbit/s, GOP 30, no audio. PSNR uses average frame MSE relative to the decoded input. Presets and achieved sizes differ. CPU and NVENC order reversed in earlier runs, so there is no robust winner. AMF failed on this machine without an AMD adapter. Default D3D11 to NVENC failed. Selecting vendor 0x10de explicitly succeeded. Negotiate the adapter end to end and verify initialization with real frames before offering a path. No zero-copy claim is supported until resource ownership, fences and copy counters are observed.

## P5 · Persistence and recovery

| 10,000 clips | Create ms | Commit median / p95 ms | Close ms | Reopen ms | Closed bytes |
|---|---:|---:|---:|---:|---:|
| Compact JSON plus synced journal | 38.57 | 2.28 / 4.77 | 0.11 | 32.64 | 247,527 |
| SQLite WAL, synchronous FULL | 33.21 | 2.20 / 3.95 | 6.04 | 14.37 | 196,608 |

One warm-up and seven measured projects per format with alternating order. Each project applies 100 durable two-row edits. Commit percentiles pool 700 observations. Full reloaded state is verified. JSON replays the journal while SQLite includes checkpoint cost at close. Python serialization overhead affects results.

Both formats recovered revision 99 from a deliberately interrupted final edit and revision 100 after abrupt exit following commit. Four process-exit checks passed. Power loss, disk failure, directory durability, journal compaction, concurrency, corrupted databases and schema changes remain untested. Trial SQLite as an internal store while retaining a portable interchange representation.

## P6 · Deployment smoke test

windeployqt staged 55 files totaling 285,229,235 bytes including a 211,091,968-byte FFmpeg executable. The QML probe completed 1,000 updates with 1,039 frames decoded and a D3D11 renderer on a restricted PATH. A hidden-window attempt timed out, so the presentation probe now runs visibly.

This is a development-host smoke test. Existing system runtimes may still satisfy dependencies. It covers the Qt host and playback helper only. A clean VM, dependency minimization, license review, SBOM, signed installer, rollback and offline verification are still required. Do not ship the benchmark staging folder.

## Next decision gate

The [integrated follow-up](INTEGRATED_TRIALS.md) now measures 4K playback, timing and native GPU transfers. The following paragraph records the original gate.

Combine the edit kernel, persistent decoder and QML viewport into a single instrumented path. Add sample-clocked audio, cancellation by generation, gap and reverse handling, and offline media. Compare the same native plan to a persistent MLT adapter. Repeat on 4K Long-GOP material and a second device. Require the exact-output, memory and recovery checks in the [test matrix](TESTING_STRATEGY.md) before accepting the permanent stack.
