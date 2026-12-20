# LibreStory | Testing strategy

Run `python -B experiments/timebase.py` with Python 3.10+ for rational arithmetic and half-open lookup. Additional [Windows experiments](../experiments/README.md) exercise selected paths. The matrix below describes full acceptance criteria. The [first trial results](TRIALS.md) identify which subsets have evidence.

## Fixture contract

Generate deterministic fixtures locally from a recorded seed and pinned tools. Record generator, input hashes, stream time bases, expected edit decisions, presentation times, sample counts, color metadata, rights and tolerances in a versioned manifest. Keep personal recordings out of the repository. Store large regenerable files outside Git. A golden update needs a documented reason and independent review of the diff.

| Fixture | Input and operation | Oracle and gate |
|---|---|---|
| T01 Exact time | 24, 25, 30, 60 and 24000/1001, 30000/1001, 60000/1001 fps at 44.1, 48 and 96 kHz. Split and rejoin at 10k boundaries. | Rational reference, no overlaps or missing samples, absolute quantization ≤ half a sample. |
| T02 VFR | Unequal frame durations, negative origin, B-frames, gaps, nonzero timecode and discontinuity. Seek from both directions. | Independent frame-ID map at boundary minus one tick, boundary and plus one tick. Explicit policy for damaged timestamps. |
| T03 Sources | H.264, HEVC Main10, AV1, VP9, ProRes, PNG alpha, JPEG, WAV, FLAC and AAC. Include portrait rotation, non-square pixels, multiple streams and audio-only. | Probe report matches manifest. Unsupported paths fail explicitly. Confirm selected stream and orientation. |
| T04 Editing | Linked screen, audio and face camera. Crop, split, move, ripple, roll, slip, slide, reverse, speed, delete, undo, redo. Try locked neighbors. | Stable IDs, exact source spans, independent halves, one undo per gesture, rejected commands leave state unchanged. |
| T05 Compositing | Moving patch, alpha edges, crop, blur, zoom, crossfade, title, caption and two-layer gap. | Pixel masks and reference frame IDs, no repeated frame in gap, transition continuous across preview windows. |
| T06 Audio | Stereo channel IDs, tone, silence, click, gain, mute, solo, pan, overlapping sounds, fades and limiter. | Decode PCM, compare event indices, peak, RMS, polarity, channel order and silence. Same routing on direct and rendered paths. |
| T07 Storage | Old, future, truncated or malformed project. Missing and relocated media. Crash during each write. | Original bytes unchanged, recovery selects a complete revision, editable data preserved, rejected opens preserve current session. |
| T08 Scale | 100, 1k and 10k clips with repeated and distinct sources, sparse cuts, long paths, 12 tracks and 100 history operations. | No command-length failure, bounded history, no UI blocking, undo to original semantic digest. |
| T09 Robustness | Controlled truncated media, unsupported profile, limits on memory, storage and worker runtime. | Report bounded failure, editor stays responsive, no unapproved access or partial destination. |
| T10 Concurrency | Scrub, invalidate proxies, cancel export, hot unplug audio and reset graphics during playback. | No stale presentation, deadlock, double release or lost project. Verify software fallback. |
| T11 Delivery | Range starts inside a fade, ends inside reverse, output already exists. Include 1080p, 4K and 8K proxy workflows. | Independently decode full and range renders. Match event boundaries and channels. Export uses originals, cancel preserves prior output. |
| T12 Soak | 4 h edit/play/undo loop with simultaneous background jobs and one-hour sync run. | Apply [performance budgets](PERFORMANCE_STRATEGY.md), inspect memory slope, queue depth, missed presents and audio underruns. |
| T13 Desktop | Keyboard only, mixed DPI, screen reader, layout reset, second monitor removed, interrupted install/update. | Reach controls, restore windows on screen, preserve user settings and projects after uninstall. |

## Comparing signals

1. Generate encoded frame numbers, motion, flat patches, grayscale ramps and alpha wedges. Align by PTS and compare in a declared common color space. Exact hashes apply to deterministic lossless integer paths only. For SDR CPU/GPU equivalence start with 99.9% of channel samples within two 8-bit codes, maximum four, on uncompressed fixtures. Treat geometry and timing failures separately. Calibrate HDR tolerances in a declared display transform. Use visual heatmaps and inspect outliers.
2. Generate a flash and an impulse at known shared times. Cross-correlate the decoded result against the independent source after accounting for documented codec priming and padding. Require exact event indices for passthrough PCM, and ≤ one sample for the reference resampler after delay compensation. For lossy codecs compare content, channel order, envelope and timing independently. Verify audible-device sync separately from muxed timestamps.
3. For lossy output, compare matched codecs and presets against a versioned reference encode. Record per-frame quality and worst outliers. Do not equate identical duration or a successful process exit with correct output.
4. Save failing seeds, minimized edit lists, build metadata, anonymized traces and difference images. Never replace expected data automatically after a failure.

## Execution layers and release policy

- **Every change** runs deterministic model tests, schema migrations, command replay and headless fixture checks. Use property tests over edit sequences, checked arithmetic and ownership invariants. Compile a GUI-independent target.
- **Integration** tests use real decoders, containers, devices and worker cancellation. Use schedule perturbation and thread sanitizers on supported hosts, address and undefined-behavior sanitizers, leak checks, and bounded parser fuzzing on generated local fixtures. Isolate unsafe inputs from user files and networks.
- **Desktop** runs one scripted import-to-export journey on a clean Windows profile, then human review for focus, motion, drag precision, accessibility, actual device audio and presentation.
- **Hardware qualification** records separate CPU, integrated Intel, NVIDIA and AMD results. Run Linux and macOS jobs as ports become supported. Mark unavailable hardware untested. Avoid using virtual GPU results as driver qualification.
- **Proposed CI** starts with pinned, read-only, path-filtered checks for formatting, tests, static analysis, dependency and license review, secret scanning and documentation links. Cancel superseded work. Keep expensive jobs manual until a budget is agreed. No workflow is enabled by these documents.
- **Release** requires reproducible clean builds, coverage of critical paths, install/update/rollback checks, SBOM, source-to-binary mapping, signature verification and a clean security review. A failed gate blocks promotion. Candidate artifacts are never published from untrusted pull requests.
