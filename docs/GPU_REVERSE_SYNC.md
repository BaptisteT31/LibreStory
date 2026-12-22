# LibreStory | Three-layer 4K playback and a real-time hour

**21 December 2026 · Phase 1 · Architecture remains provisional**

Keep the native GPU compositor and the bounded reverse window in the next prototype. Prepare the reversed segment before playback. Leave the full cutaway cache optional. Neither adapter met the 0.5% missing-frame comparison point at full resolution, even though the console compositor exceeded 30 fps on average.

[Build and reproduce](../experiments/integrated/GPU_TRIALS.md) · [Earlier integrated trial and input hashes](INTEGRATED_TRIALS.md) · [Proposed performance budgets](PERFORMANCE_STRATEGY.md)

## Native paths

Qt selects a hardware adapter by vendor and LUID. FFmpeg retains the D3D11 device created by Qt. Importing the FFmpeg device into Qt crashed during the first scene graph experiment. Device enumeration order also varied between programs. The new path checks the vendor and enables multithread protection. The console logs identify both vendor and device.

The compositor copies the visible part of each decoder array slice into a shader-readable texture on that GPU. A compute shader reads the [P010 and NV12 planes](https://learn.microsoft.com/en-us/windows/desktop/api/dxgiformat/ne-dxgiformat-dxgi_format), converts limited-range SDR to RGB and composites the two cameras, dissolve, inset, lookup table and optional third layer. The worker submits deferred commands with [context state restoration](https://learn.microsoft.com/en-us/windows/desktop/api/d3d11/nf-d3d11-id3d11devicecontext-executecommandlist). Qt imports the RGBA texture through [QSGD3D11Texture](https://doc.qt.io/qt-6/qnativeinterface-qsgd3d11texture.html). The scene node and pending previews hold references to prevent premature reuse.

Steady playback has no explicit CPU pixel readback. GPU-local copies remain, and the OS may move surfaces for display. Validation maps staging textures. The automatic Qt test takes a screenshot after timing ends. The 8-bit SDR shader uses nearest sampling and a declared BT.601 conversion. The earlier CPU path uses bilinear scaling and different compositing arithmetic. Timings across these paths do not measure equivalent filtering quality. HDR, 10-bit output and production-quality filtering remain open.

## Correctness

- Twelve complete UHD output textures per device and policy were compared with an independent CPU calculation over software-decoded planar YUV. Checks include both gaps, the beginning, middle and end of the reverse clip, a dissolve and effect bypass. Across 72 comparisons (two adapters, three policies, twelve frames each), the maximum difference was one 8-bit code and alpha was opaque. The two prepared policies were rerun after the original session ended.
- The decoder rejects missing timestamps and retries once from the beginning of the short fixture when a seek lands too late. All 40 targeted positions on the two devices matched, including one recovery per device. Replaying from zero needs a bounded keyframe-based alternative before use on long footage.
- The CPU cache produced the same hashes as direct reverse access for all 15 frames at each quality. A second three-layer render verified 25 edit positions and all remaining reverse frames against fresh uncached state.

## Reverse playback

For each configuration the test runs the same 15 frames in direct, cached, cached and direct order. The table reports mean total milliseconds of the two runs for each policy, including cold window fill. Direct access seeks for every frame. The cache seeks once, decodes forward, then serves reduced images in reverse. The CPU rows measure only the cutaway. The GPU rows include all layers, a simultaneous jump on the two main sources and a wait for each completed output.

| Configuration | Direct ms | Cached ms | Relative speed |
|---|---:|---:|---:|
| CPU · 720p proxies | 1,779.28 | 488.70 | 3.64× |
| CPU · UHD sources, 1080p composition | 28,072.17 | 2,096.81 | 13.39× |
| CPU · UHD sources, UHD composition | 60,650.74 | 3,086.83 | 19.65× |
| Intel · UHD composition | 1,647.36 | 352.73 | 4.67× |
| NVIDIA · UHD composition | 1,855.20 | 564.29 | 3.29× |

The reverse interval lasts 500 ms. Averages conceal a large first-frame cost. The 15 reduced RGBA tiles occupy 29.66 MiB at 960×540. Preparing them on the worker before playback removed all third-layer decoding during that interval. Preparation including GPU completion took 251 ms on Intel and 142 ms on NVIDIA in the timed passes. The CPU stress run with the cache sustained 2.06 fps at half resolution under concurrent load. The isolated reverse gain does not make the entire CPU timeline real time.

## GPU work versus actual presentation

Each row below covers 360 complete output textures. The console uses a shifted first cut, one warm frame and a D3D11 event wait after every frame. Preparation is outside the timed interval. Machine load varied across runs.

| Adapter | Policy | Frames/s | p95 ms | First reverse ms | All 15 reverse ms |
|---|---|---:|---:|---:|---:|
| Intel | On demand | 51.19 | 34.11 | 295.38 | 430.10 |
| Intel | Reverse prepared | 71.55 | 23.29 | 112.91 | 210.69 |
| Intel | Whole cutaway | 104.43 | 14.54 | 121.80 | 221.89 |
| NVIDIA | On demand | 45.87 | 46.50 | 352.57 | 574.99 |
| NVIDIA | Reverse prepared | 51.56 | 31.93 | 133.00 | 372.92 |
| NVIDIA | Whole cutaway | 45.32 | 41.19 | 750.06 | 1,025.13 |

The optional whole-cutaway cache visits the 200 distinct source indices in order. It retains reduced textures for the fixed source and scale, within a 448 MiB payload cap. It prepared **395.51 MiB** of textures in 1.27 seconds on Intel and 0.72 seconds on NVIDIA. The third decoder then performed zero reads during the timed pass. Jumps on the two main sources remain. The NVIDIA run had an especially slow first reverse frame.

The Qt runs restore the first cut after a seek storm. They use a 16-frame queue, no audio preroll, an 8 ms scheduling lead and a 48 kHz silent device stream. A distinct swap counts the first Qt frame-swap notification for that image ID. Offset percentiles use absolute values for observed IDs. Missing IDs are counted separately.

| Adapter | 24 s policy | Unique swaps / 720 | Reverse swaps / 30 | p95 ms | Outside ±20 ms |
|---|---|---:|---:|---:|---:|
| Intel | On demand | 709 | 30 | 23.73 | 46 |
| Intel | Reverse prepared | 709 | 30 | 22.27 | 46 |
| Intel | Whole cutaway | 712 | 30 | 4.96 | 11 |
| NVIDIA | On demand | 719 | 30 | 11.00 | 18 |
| NVIDIA | Reverse prepared | 720 | 30 | 10.48 | 17 |
| NVIDIA | Whole cutaway | 696 | 27 | 8.58 | 14 |

### Ten minutes at 3840×2160

Each 600-second run renders the full UHD composition into a texture scaled for the monitor window. A separate small timing window was running throughout. The test does not measure a full-screen UHD panel. The existing 0.5% target is for **half** linear resolution. It serves as a comparison point for a more demanding full-resolution workload here.

| Adapter | Policy | Swapped / 18,000 | Missing | Reverse / 750 | Absolute p95 ms | Outside ±20 ms |
|---|---|---:|---:|---:|---:|---:|
| Intel | Reverse prepared | 17,750 | 1.389% | 716 | 25.88 | 1,134 |
| NVIDIA | Reverse prepared | 17,852 | 0.822% | 749 | 12.79 | 489 |
| Intel | Whole cutaway | 17,653 | 1.928% | 747 | 4.23 | 273 |

The Intel timestamp log recorded 49 recoveries and the NVIDIA log recorded 50 with just the reverse prepared. Of these, 49 on each adapter occurred when returning to source frame 11. The decoder rejected a late timestamp and replayed from the start. Preparing the entire cutaway improved observed lag and reverse coverage on Intel but increased total misses.

Windows process counters were sampled approximately every 15 seconds. Peaks in different columns can occur at different times. Dedicated and shared bytes include all adapters used by this process. They are not a local heap budget or a complete system inventory.

| Run | Samples | Private MiB | Dedicated GPU MiB | Shared GPU MiB | Committed GPU MiB |
|---|---:|---:|---:|---:|---:|
| Intel · reverse prepared | 39 | 2,836 | 0 | 2,528 | 2,579 |
| NVIDIA · reverse prepared | 35 | 2,541 | 1,962 | 276 | 2,261 |
| Intel · whole cutaway | 33 | 3,611 | 0 | 3,287 | 3,344 |

Of 347 misses in the full-cache Intel run, 305 occurred within 16 frames of a main-source loop boundary. The 16-frame queue can bring a costly seek forward in time. Investigate command scheduling and the main decoder discontinuity before committing more memory to the third angle.

## One hour at playback speed

The test played the raw frames and samples from the [same program as the offline timing check](INTEGRATED_TRIALS.md). A small visible Qt Quick window displayed the 16×16 flash stream at 30000/1001 fps. The Windows output received 48 kHz stereo PCM in five one-second buffers. Each positive impulse was attenuated to one signed 16-bit least significant bit. The test did not record audio or change system volume.

The scheduler targets each absolute video timestamp against [waveOutGetPosition](https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-waveoutgetposition), with an 8 ms rendering lead. At the first [Qt frameSwapped notification](https://doc.qt.io/qt-6/qquickwindow.html#frameSwapped) for each painted ID, it records the actual device position. Positive offset means the swap came after the pulse position. This measures application presentation relative to the device counter. It does not measure photons, acoustic output or the audibility of a one-bit pulse. The timing window ran while other workloads started and stopped, including CPU tests, GPU trials and compilation. The hour is independent of the three UHD tests.

| Timing check | Recorded result |
|---|---:|
| Elapsed real time | 3,603.715 s |
| Device sample frames completed | 172,972,800 |
| Empty software queue observations | 0 |
| Expected and observed flash / impulse pairs | 122 / 122 |
| First and last marker offsets | −1.646 / −1.521 ms |
| Last minus first | +0.125 ms |
| Change between medians of first and last ten markers | +0.302 ms |
| Maximum absolute marker offset | 14.938 ms |
| Marker range, maximum minus minimum | 18.833 ms |
| Unique swaps / expected | 107,700 / 108,000 |
| All observed swaps, absolute p50 / p95 / p99 | 1.19 / 3.17 / 7.42 ms |
| All observed swaps outside ±20 ms | 221 |
| Largest single absolute offset across all swaps | 313.69 ms |

**The device-clock test completed and the strict stability check failed.** The 122 markers stayed within ±20 ms and the endpoint change was below 5 ms. The verifier also requires the entire marker range to stay within 5 ms. The observed 18.83 ms range includes transient jitter. It should not be read as 18.83 ms of accumulated drift. Across the complete program, 214 IDs were skipped before submission and another 86 had no distinct swap. The software queue check alone cannot exclude driver underruns.

## Decision and remaining work

Keep C++20, Qt Quick, native FFmpeg, the audio clock and GPU-resident composition under evaluation. Retain the CPU proxy option. Keep the 15-frame window as the default GPU policy for this experiment. A real cache needs invalidation by media identity, source interval, geometry, color settings and device generation.

These are single-machine measurements on Windows 11 with Intel Arc Pro integrated graphics and an NVIDIA RTX 2000 Ada Laptop GPU. The fixed 12-second synthetic edit repeats and uses the same source twice at different positions. Retest on independent camera footage and another machine. Trace waits at main-source jumps, improve scheduling around keyframes and measure physical A/V output with external instrumentation. The [release and recovery checks](TESTING_STRATEGY.md) still apply.
