# LibreStory | Phase 1 results

**21 and 22 December 2026 · Evidence for the [accepted architecture decisions](adr/README.md).** One Windows 11 laptop, Core Ultra 9 185H, 32 GiB RAM, Intel Arc Pro integrated graphics and NVIDIA RTX 2000 Ada 8 GiB, on AC. Qt 6.8.1 MinGW, GCC 13.1, FFmpeg 9.1 and MLT 7.42 from the pinned MSYS2 archives. All media is synthetic. Results on other machines, AMD graphics, a second Windows installation and long camera footage are **untested**.

## Summary

| Question | Result | Limit |
|---|---|---|
| Is the sought picture the right one? | Yes in every comparison with a sequential software reader that never seeks | Negative-origin containers could not be generated |
| Is seek recovery bounded? | Late targets in a 3 minute file: p95 3457 to 211 ms on Intel, 3337 to 207 ms on NVIDIA | Raw elementary streams are refused |
| Can the monitor hold 4K30 with three layers? | 0.06 to 0.18 % missing over ten minutes, half and full UHD, both adapters. Target 0.5 % | 3.6 to 4.2 GiB of private memory, above the proposed 4 GiB in one of four runs |
| Is reverse playback safe to cache? | Yes. Identical images after source, speed, crop, color, size and direction changes | Device loss is simulated, not forced by the driver |
| Is audio and video timing stable for an hour? | Yes at the device counter. The final hour passes the strict verdict with a 2.23 ms marker range against a 5 ms limit | One passing hour, without 4K load. Physical output is untested |
| Native FFmpeg or MLT? | Both exact on one shared plan. Native is about 12 times faster and uses a quarter of the memory | One 720p H.264 plan. Effects were not compared |
| Can Qt Quick carry the timeline? | 10,000 clips meet the 33/50 ms budget during 4K decode and across two display scales | Missed during continuous window resize, and narrowly at 188 % and 250 % scale |
| Journal or SQLite for the project? | Journal: no silent damage. SQLite: 23 of 150 byte flips loaded silently wrong | Power loss was not modelled |
| Does it run outside the development setup? | Yes, isolated folder, no developer path, GPU and software-only runs | No clean VM or second machine |

## Seek identity and recovery

The original trial replayed files from the start after a "PTS overshoot". The container seek was not late. FFmpeg's HEVC decoder with one codec thread, which is how hardware decode runs, can return a picture queued before `avcodec_flush_buffers`. It happens when the previous request was two pictures before a keyframe. H.264 and multithreaded software decode are clean. No wrong picture was ever delivered, only wasted work.

The decoder now drains stale output after a flush, seeks to an indexed keyframe, and stops with a typed error after four attempts, 1,200 pictures or five seconds. The most pictures decoded for one late request fell from 5,095 to 299. Skipping non-reference pictures before the target halves the work again. Open GOP, MPEG-TS, variable frame rate, trimmed MP4, cancellation and end-of-file cases pass.

## Sustained 4K playback

Half and full refer to the composite size. Sources are always UHD, one HEVC Main10 and one H.264, plus an independent third layer that jumps every half second. Each run plans 18,000 frames.

| Ten-minute run | Missing | p95 absolute lag | Over 20 ms | Private MiB |
|---|---:|---:|---:|---:|
| Intel full, previous policy | 250 (1.389 %) | 25.9 ms | | |
| NVIDIA full, previous policy | 148 (0.822 %) | 12.8 ms | | |
| Intel half, bounded seeks | 91 (0.506 %) | 10.9 ms | 496 | 2331 |
| NVIDIA half, bounded seeks | 62 (0.344 %) | 7.4 ms | 264 | 2079 |
| Intel half, standby and 8-frame preroll | 11 (0.061 %) | 6.1 ms | 17 | 3941 |
| NVIDIA half, standby and 8-frame preroll | 32 (0.178 %) | 7.5 ms | 151 | 3594 |
| Intel full, standby and 8-frame preroll | 16 (0.089 %) | 3.9 ms | 24 | 4171 |
| NVIDIA full, standby and 8-frame preroll | 14 (0.078 %) | 5.3 ms | 135 | 4054 |

Tracing each frame from request to swap located the loss. A jump deep into a GOP submits up to 27 decodes at once. Presentation shares the same immediate context and waits behind them for about 80 ms, although 15 finished frames sit in the queue. More lookahead cannot fix that. A standby decoder per layer now prepares the next known jump at a slow pace and is swapped in. All 720 compared outputs per adapter are identical with and without it.

Alternating one-minute runs gave 0.444 to 0.056 % on NVIDIA. On Intel the first version was inconsistent, 0.444 to 0.426 %. It did not look past the cached reverse clip. After that fix three new pairs gave 0.574 to 0.352 %, and 0.204 % with preroll. One long run per profile was made, so small differences between profiles have no meaning.

## Reverse playback, invalidation and device loss

`tileproof` compares eight clips with a double-precision software reference on both adapters, at two sizes. The largest error is one 8-bit code. Reverse ranges cross keyframes. Cache keys contain source, frame, crop, size, color and device generation. The byte bound includes leased textures, and a fully leased budget refuses work. Two planted defects, a key without crop and a texture used without a lease, are detected.

For 45 reversed UHD HEVC frames on Intel, 15-frame windows reduce 45 seeks and 701 decodes to 2 seeks and 108 decodes, 2,334 to 357 ms in total. The first frame of a window can still take 80 to 240 ms, so windows must be prepared ahead. After a simulated loss every reference to the old device is released, the CPU proxy delivers its first picture in about 95 ms, and a new device reproduces identical images in 0.4 to 0.6 s. The edit is never touched.

## Media engine

Both engines stay open and evaluate one immutable plan with cuts, a dissolve, a gap and a reversed clip. Every output is checked by an embedded frame number and by PCM samples.

| 1280×720 H.264, 16-bit PCM | Native FFmpeg | MLT 7.42 |
|---|---:|---:|
| Wrong pictures, gaps, dissolves or samples | 0 | 0 |
| Sequential evaluation | 3,530 fps | 298 fps |
| Random frame p50 / p95 | 4.1 / 9.0 ms | 8.7 / 24.2 ms |
| Private memory | 81 MiB | 358 MiB |
| Cancel a request, p95 | 0.48 ms | no equivalent in the pull API used |

MLT needs an explicit black clip for gaps. A bare playlist blank returned a picture that was not black. On variable frame rate input it chose the neighbouring picture for 498 of 948 outputs, never more than one away. That is a different rounding policy, not a defect, but it cannot be selected from the plan. The earlier GES failure stands.

## Timeline and shell

1,500 native window messages per run drag linked clips, scroll, zoom, scrub and undo on 10,000 clips and 12 tracks. State is exact after 100 edits and 100 undos in every run. Times run from posting the message to the return of the buffer swap. They exclude the input device and the panel.

| Condition | p95 | p99 | Budget 33 / 50 ms |
|---|---:|---:|---|
| Idle, 100 % display | 26.1 | 29.4 | met |
| Two UHD decodes, Intel / NVIDIA | 21.6 / 21.3 | 27.5 / 28.0 | met |
| Edit on a 125 % display, navigate on a 100 % one | 32.1 | 42.2 | met |
| Same with two UHD decodes on NVIDIA | 32.6 | 42.1 | met |
| 188 % scale | 34.7 | 40.6 | **missed** |
| 250 % scale | 36.7 | 50.2 | **missed** |
| Window resized every 32 ms, idle | 122.9 | 168.0 | **missed** |

The first runs mixed messages from the real cursor with the injected ones and are discarded, except the resize row, whose latencies are far beyond that error. Keyboard navigation, IME, screen readers and docking were not exercised.

## Project storage

The journal survived 36 interrupted write boundaries, 32 simulated disk-full failures, truncation at every byte and 12 process kills. No byte flip loaded silently wrong. Each was reported, or recovered from the previous generation, or left the content intact. SQLite survived interruptions too, but 23 of 150 byte flips opened with a silently wrong edit because its pages carry no checksum by default. Commit p50 is equal at 2.2 ms. SQLite reopens 10,000 clips faster, 20 against 57 ms, and compacts faster, 5 against 27 ms. Both stay well inside interactive limits. Migration from two older schemas, refusal of a future schema and relinking pass.

## Audio clock

Each hour plays 108,000 frames at 30000/1001 fps against the sample position of the Windows output device, with 122 markers. The verdict fails when a marker is missing, the absolute offset exceeds 20 ms, the marker range exceeds 5 ms or the queue runs empty.

| Run | Marker range | Largest offset | Missing frames | Over 20 ms | Verdict |
|---|---:|---:|---:|---:|---|
| Hour, normal scheduling (earlier) | 18.83 ms | 14.94 ms | 300 | 221 | **fail** |
| Hour, multimedia scheduling, 4 ms timer | 5.08 ms | 2.88 ms | 31 | 59 | **fail**, range only |
| Hour, multimedia scheduling, 1 ms timer | 2.23 ms | 3.77 ms | 3 | 3 | **pass** |
| 5 min, normal scheduling, twice | 4.27 / 2.67 ms | 3.00 / 1.88 ms | 2 / 3 | 9 / 3 | pilot |
| 5 min, multimedia scheduling, twice | 4.19 / 4.58 ms | 3.23 / 3.00 ms | 0 / 0 | 1 / 0 | pilot |
| 5 min, multimedia scheduling, 1 ms timer | 1.52 ms | 3.17 ms | 0 | 3 | pilot |

There is no drift. In the passing hour the median of the final ten markers is 0.25 ms from that of the first ten, and the audio queue never ran empty. Registering the interface and render threads for multimedia scheduling removes most late frames. The remaining spread is mainly the 4 ms timer that polls the clock. Polling every millisecond narrows it enough for a full hour to pass. The limit was not relaxed. That hour still contains one isolated stall of about 114 ms, which cost two or three frames and did not touch the audio.

These runs do not decode 4K footage at the same time. An independent decode of the one-hour reference file places all 122 markers within 0.01 ms, so the rendered samples are correct.

Physical synchronization is **untested**. The protocol for a later session: a photodiode on the flash marker and the headphone output feed two channels of one recorder, so both share a clock. Record 120 markers over an hour, report the offset distribution and declare the photodiode rise time and the panel scan position as the error bound. This needs equipment and consent to record.

## Packaging

`package_trial.py` stages 152 files, 205 MiB, in a path with spaces and an accent. The dependency closure has no gap. With only the Windows directories on the path, all non-Windows modules load from that folder, the process opens no socket, and both a D3D11 run and a software-only run present 360 of 360 frames.

Three points must be settled before any distribution:

1. The prebuilt FFmpeg drags in encoders, SVG and network libraries the editor does not need. Build a reduced FFmpeg.
2. Qt uses the older msvcrt runtime and the media stack uses UCRT in one process. Build everything with one toolchain.
3. License texts and corresponding source are not collected. The jbigkit package is tagged GPL-2.0 without "or later", so its terms need checking or the library must go.

## Reproduce

```powershell
python -B experiments/integrated/seek_fixtures.py
python -B experiments/integrated/engine_fixtures.py
./experiments/integrated/build.ps1
python -B experiments/integrated/evidence.py my-seek seekproof 0 A.mp4 strict bounded
python -B experiments/integrated/evidence.py my-tiles tileproof 0 full
python -B experiments/integrated/evidence.py my-standby gpu 0 half checkstandby
python -B experiments/integrated/evidence.py my-monitor studio intel 600 16 8 warm standby
python -B experiments/integrated/evidence.py my-engine engines native
python -B experiments/integrated/evidence.py my-timeline timeline 0 fixed intel
python -B experiments/integrated/evidence.py my-clock live 9000 mmcss 1
python -B experiments/recovery.py
python -B experiments/integrated/package_trial.py my-package
```

Each run identifier is used once. Commands, input hashes, power state, output and logs stay together in the ignored `build/evidence` directory. `trace_report.py` and `stage_report.py` read those directories.
