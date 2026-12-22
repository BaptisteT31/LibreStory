# LibreStory | Performance strategy

**Proposed targets.** The [first native experiments](TRIALS.md) measure selected paths. End-to-end editor performance remains unqualified. Use a fixed Windows 11 reference laptop with 32 GiB RAM and an 8 GiB discrete GPU. Publish a machine profile with each future result.

## Proposed acceptance budgets

Use the reference laptop on AC as the initial reference. Record OS, driver, active adapter, power profile, backend, build ID, input hashes, codec profile, GOP, bit depth, resolution, scaling, quality and cache state. Keep a second CPU-only profile with proxies and an 8 GiB RAM machine in the matrix. Never combine native and proxy results.

| Scenario | Gate to try | Measurement |
|---|---|---|
| Startup to responsive blank editor | cold p95 ≤ 3 s, warm ≤ 1.5 s | 20 launches each, separate boot-cold from cache-warm |
| 10k clips, 12 tracks, 100 edits | pointer-to-paint p95 ≤ 33 ms, p99 ≤ 50 ms, undo p95 ≤ 25 ms | 1,000 events during drag, zoom and scroll, log missed presents |
| Seek to correct image | warm p95 ≤ 80 ms, cold ≤ 250 ms on 1080p proxies | 200 seeded seeks across GOPs, time first matching PTS after final request |
| 1080p60, two layers, title and gain | ≤ 0.1% late or missing frames, no underruns | 10 minutes, 4 audio tracks, no proxies |
| 4K30 HEVC Main10 + PiP + LUT | ≤ 0.5% missing at half linear resolution | 10 minutes, record full-resolution result separately |
| 8K24 single track | ≤ 1% missing using 1080p proxy | report native separately, no native guarantee |
| AV sync | absolute offset ≤ 20 ms, change ≤ 5 ms over 1 h | repeated flash and impulse, measure output and presentation separately |
| Memory at 10k clips | editor + workers ≤ 4 GiB private bytes, ≤ 3 GiB local GPU for 4K case | log peaks and settled values, ≤ 5% growth over final hour of 4 h loop |
| Export | 5 minutes 1080p30 two layers ≤ 300 s, 4K30 ≤ 600 s | median of 5 warmed runs at matched codec, preset and quality, validate output |
| Interruptibility | stop obsolete preview work within 100 ms p95 | scrub under export and proxy load, count stale presentations separately, require zero |

## Instrument before optimizing

1. Attach revision, sequence, frame PTS, sample range and job ID to request, decode, filter, submit, present and audio timestamps. Record CPU time, queue wait and depth, dropped frames by reason, underruns, copy bytes, cache hits, GPU timestamps and residency. Use ETW and GPUView on Windows plus process counters. Export local traces on request, with paths stripped.
2. Bound pools in bytes. At 3840×2160 an unpadded NV12 frame costs 11.87 MiB, P010 23.73 MiB and RGBA16F 63.28 MiB. A single RGBA16F copy at 60 fps moves about 3.71 GiB/s of payload. Include row pitch, reference surfaces, driver allocations and intermediate targets in live counters. A shared handle alone cannot prove zero-copy.
3. Start with one visible GOP per active source within a byte cap, two ready frames and a small read-ahead queue. Reuse surfaces only after GPU fences. Evict speculative work first, reduce preview scale with hysteresis, then offer proxies. Preserve original media, export settings and continuous audio. Use SIMD through measured library paths before custom kernels.
4. Prioritize audio, current display, interactive seeks, sequential prefetch, export and indexing in that order. Reserve export progress under load. Cancel by generation and discard late results. Compare warm and cold runs, include failures, publish raw data and repeat a >10% regression on the same host before gating it. Never optimize away reference checks.
