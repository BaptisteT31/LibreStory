# LibreStory | Integrated Windows trial

**20–21 December 2026 · Phase 1 · Architecture remains provisional**

The [next experiment](GPU_REVERSE_SYNC.md) adds GPU composition, bounded reverse playback and an hour on the audio device. This page records the earlier CPU baseline.

Keep C++20, Qt Quick and direct FFmpeg libraries together for the next iteration. Use an audio sample clock, a bounded queue and revision checks on completed work. Preserve a proxy path. Hardware decode into a CPU compositor still has a transfer cost. Require a same-adapter compositor and a longer presentation test before choosing the permanent GPU architecture.

[Build and run](../experiments/integrated/README.md) · [Earlier prototypes](TRIALS.md) · [Acceptance budgets](PERFORMANCE_STRATEGY.md)

## Two real-time clocks

The native decoder reads the H.264 and HEVC streams, checks the exact target timestamp and reuses its state until a discontinuity. A worker scales and composites the frames with libswscale and QImage. Both streams reset to source frame 15 every 180 timeline frames. That jump needs a seek and decoder preroll. A linked roll changes the angle and synthetic audio mix together. Each 12-second loop has six shots, five dissolves, an inset and a one-dimensional LUT.

### CPU frames against the audio device

Each run covers 18,000 timeline positions at 30 fps. Both sources decode at 3840×2160. The output buffer is 1920×1080. The test samples the Windows 48 kHz stereo output device while sending zeros. An image counts as ready if rendering completes before its audio interval ends. Both skipped IDs and late completions count as misses. This is a more permissive test than actual presentation.

| Lead limit | Rendered | Ready | Miss rate | Render p50 / p95 / p99 ms | Peak private MiB |
|---|---:|---:|---:|---:|---:|
| 1 frame | 16,236 | 15,546 | 13.633% | 12.27 / 29.24 / 156.03 | 545 |
| 16 frames | 17,991 | 17,982 | 0.100% | 11.06 / 23.22 / 40.90 | 671 |

The one-frame run missed 2,454 deadlines. Of those, 1,779 fell in the first 18 frames after a jump. In the buffered run nine frames were skipped and nine completed late. The 16-frame limit trades approximately 126 MiB of peak private memory for up to 533 ms of lookahead. It clears the 0.5% engine budget on this sequence.

These runs took place on different days. The first run used the original timing harness with one frame of lead, no retained queue and C++ stream logging. The second retained the actual images in a deque and used C stdio. Other development work ran on the laptop. Both jobs stop at the last render, so a full buffer can end the test roughly half a second before playback of the final sample.

The change in monotonic wall time minus device time was +26.73 ms in the first run and −18.32 ms in the second, comparing median offsets in rows 301–600 and the final 300 rows. The first log shows discrete steps. The second shows a gradual change. The endpoint and output latency were not independently instrumented. This difference between clocks is not a measurement of lip sync. It supports scheduling picture against device samples and testing explicit clock discontinuities.

### Qt Quick presentation

The separate 24-second runs include two full loops and the visible Qt Quick window using Direct3D 11. The monitor runs in the same process as libavformat and libavcodec. The test cancels obsolete seeks, verifies the final cursor and cut after reset, and records the first swap for each painted frame. The buffered variant also schedules updates 8 ms early. The two changes are tested together.

| Input → composition | Lead | Unique swaps / 720 | Signed lag p50 / p95 ms | Swaps outside ±20 ms |
|---|---:|---:|---:|---:|
| UHD → 1080p | On demand | 662 | 21.90 / 33.17 | 505 |
| UHD → 1080p | 16 | 720 | 1.79 / 9.46 | 8 |
| UHD → UHD | 16 | 720 | 3.25 / 10.21 | 16 |
| 720p proxy → 1080p | 16 | 720 | 2.17 / 8.50 | 7 |

Every buffered run produced all 720 swaps. The worst absolute lag remained 39.17 ms at half resolution and 81.06 ms at full resolution, both within the first three frames. The unbuffered run reached 436.79 ms at frame 360. Test preroll before starting the audio device. A complete swap count can still include visibly late frames.

Lag compares the sample position at the Qt swap notification with the intended frame start. Negative means early. Missing IDs are absent from this distribution. The window scales its image to fit. A swap notification does not measure monitor scan-out or speaker delay.

A follow-up preloaded four future frames before writing audio. Both runs still presented 720 distinct images. Half-resolution p95 fell to 6.15 ms with seven swaps outside ±20 ms. Full-resolution p95 was 8.56 ms with eight outside the same interval. Play request to first audio write took 649 ms and 699 ms respectively, including PCM preparation and opening the device. This is startup latency, separate from the measured offset once playback begins. Maximum absolute lag remained 45.0 ms at half resolution and 75.5 ms at full resolution. Two short checks without preroll and a 15-frame queue took 123 ms and 161 ms to write audio. These are indicative observations with different queue depths and machine load. Keep preroll optional and off by default. Move audio preparation off the GUI thread and retest with a persistent device before adopting the policy.

### Three simultaneous video layers

The stress sequence uses the same base render with the first cut moved eight frames earlier. A third decoder reads independent ranges of A into a moving translucent inset. There are 24 slots lasting half a second each, including two empty slots and one 15-frame reverse. Timing excludes hashing, fresh-decoder replay and presentation. These are unpaced throughput figures.

| Input → composition | Frames/s | Render p50 / p95 / p99 ms | Peak private MiB |
|---|---:|---:|---:|
| UHD → 1080p | 4.35 | 87.61 / 1,338.32 / 2,503.61 | 860 |
| UHD → UHD | 3.74 | 132.26 / 1,286.07 / 2,400.02 | 884 |
| 720p proxy → 1080p | 40.68 | 18.16 / 56.50 / 88.82 | 81 |

The 15 reverse frames plus the other 23 slot entries accounted for **63.27%** of total half-resolution render time, 55.61% at full resolution and 25.62% with proxies. The reverse path seeks backward for each frame. Try decoding and retaining a bounded window in forward order for reverse playback. Prefer proxies for this workload until then. Even the proxy p95 exceeds one frame interval. No configuration is qualified for sustained real-time three-layer playback.

This workload changes both access pattern and layer count. Runtime conditions also varied, with other desktop work on the same laptop. The experiment cannot isolate the marginal cost of a third layer. Memory was sampled during rendering and excludes the second instance used for verification.

All 75 fresh-decoder image checks matched the forward render, including both intentional gaps and the beginning and end of the reverse segment. This verifies consistency within each quality. No pixel equivalence is expected between proxies and the originals.

## One-hour synchronization

The native timing generator maps each absolute frame boundary to the nearest 48 kHz sample. The test muxes PNG and mono PCM into MOV and independently decodes **108,000 frames and 172,972,800 samples** at 30000/1001 fps. The file lasts 3,603.6 seconds. Every frame and audio block had the expected starting PTS. All 122 flashes had a corresponding pulse, including the last frame.

| Measurement | Result |
|---|---:|
| Maximum absolute offset | 0.00833 ms |
| Offset range | 0.01667 ms |
| Last minus first | −0.00417 ms |
| Negative control with 1,602 samples per frame, last minus first | +899.93 ms |

The offline file clears the proposed 20 ms offset and 5 ms drift budgets. The 16×16 flashes isolate timing from rendering cost. The control is calculated in the verifier. These checks do not qualify an hour of continuous device playback, capture latency, live microphone sync, variable frame rates, resampling, codec delay or audio underruns.

## Native GPU transfers

Each adapter decodes the first 100 frames from each source using D3D11VA. A visible rectangle is copied from the decoder texture array into a local resource. The readback includes staging, mapping and row packing. Upload uses UpdateSubresource on a separate resource. A second readback verifies the upload outside the timed interval. Both copies are compared byte for byte with the CPU reference, including chroma. The CPU packs planar 10-bit values into the high bits of P010. **All 400 frames matched in both checks.**

The figures are wall-clock milliseconds, median / p95, after ten warm-up frames per path. Local copies and uploads include explicit GPU completion via a [D3D11 event query](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/ne-d3d11-d3d11_query). Readback waits on Map. These are serialized latency measurements. They include driver and synchronization overhead and exclude the CPU reference and explicit decoding calls.

| Adapter | 4K texture | Local copy | Readback | Upload |
|---|---|---:|---:|---:|
| Intel | P010 · 24.88 MB | 2.70 / 14.19 | 5.51 / 18.19 | 4.87 / 16.73 |
| Intel | NV12 · 12.44 MB | 1.63 / 38.56 | 2.92 / 4.77 | 2.75 / 9.99 |
| NVIDIA | P010 · 24.88 MB | 15.79 / 33.50 | 24.01 / 85.79 | 26.98 / 72.03 |
| NVIDIA | NV12 · 12.44 MB | 27.56 / 42.53 | 12.35 / 28.26 | 18.05 / 43.92 |

The NVIDIA P010 readback alone exceeded the 33.33 ms frame interval at p95. Intel also showed large outliers. Do not rank the GPUs by these serialized waits. Repeat with asynchronous rings and GPU timestamps. The separate transfer test does not establish texture sharing with the Qt scene graph, zero-copy presentation, cross-adapter behavior or performance of a GPU compositor.

## Reproducibility and limits

One Windows 11 laptop, Core Ultra 9 185H, 32 GiB RAM, Intel Arc Pro integrated graphics and NVIDIA RTX 2000 Ada Laptop 8 GiB. Qt 6.8.1 MinGW, GCC 13.1 with -O3, MSYS2 FFmpeg 9.1 libraries, separate FFmpeg 8.0.1 CLI and PyAV 19.1. The development environment mixes runtime versions. In an early optimized build the debugger located a crash during C++ output stream construction. The probes now log through C stdio and QFile. Pin a coherent compiler and runtime set before packaging.

Synthetic MP4 inputs, 240 frames each, time base 1/30000, 30 fps, SDR preview. Keyframes were observed at 0, 2, 4 and 6 seconds on both originals. A uses a 1920×1080 Mandelbrot generator enlarged to UHD before Main10 encoding. B uses a native UHD test pattern. The proxies are intra-only H.264 at 1280×720. The inputs have no declared primaries or transfer curve. Pixel equivalence before color conversion is independent of preview color accuracy.

| File | SHA-256 of recorded input |
|---|---|
| A.mp4 | `9c86e080b250ecf55d90167520c80a4c2aa52f729f6979fb5330af9889a7716c` |
| B.mp4 | `60b52d1ef923df7b4e40bef22b200a7af9b1938d5a65b19364e73dfda125a2d8` |
| A-proxy.mp4 | `8a2888d5ae1ab195afccd1c76892be26caa2450607a17589b165665923520cfc` |
| B-proxy.mp4 | `362fcfc39ecf4c861ac2ea2532b9fb98c70a3d68192ff933ce3d5b0e60c0e7c4` |

No CI was used. Source hashes may change with the encoder and driver. Results are single runs on a shared development machine. They do not prove sustained behavior on unrelated footage or a second computer.

## Before architecture approval

1. Measure ten minutes of actual presentation, including late and missing swaps, and one hour of real audio output with independently captured flash and impulse timing.
2. Keep decoded textures on one adapter through color conversion, effects and Qt presentation. Measure resource lifetime, fences, local memory and device recovery. Compare asynchronous copies with this serialized baseline.
3. Test long, non-repeating camera footage and screen recordings. Repeat on another machine and compare with a persistent MLT adapter using the same plan. Preserve the [recovery and release gates](TESTING_STRATEGY.md).
