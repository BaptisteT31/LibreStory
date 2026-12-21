# LibreStory | Roadmap

The first target is a complete, recoverable screen-recording edit. A user should be able to remove a pause, keep speech and face camera together, undo the cut, reopen the project and export what the monitor showed. No release date is promised.

## Milestones

| Phase and status | Deliverable | Acceptance and validation |
|---|---|---|
| 0 · In review | Inventory, migration matrix, risk register, baseline and source research | Account for every active component. Separate measured results and assumptions. Keep historical data private. |
| 1 · In review | [Windows comparison](docs/TRIALS.md), [integrated 4K trial](docs/INTEGRATED_TRIALS.md), [GPU playback](docs/GPU_REVERSE_SYNC.md) and [phase 1 results](docs/PHASE_1_RESULTS.md) | Sustained frame misses are resolved on the test laptop. Physical A/V output, AMD and a second machine remain untested. The owner decides on the recommended stack. |
| 2 · Proposed | Build system, module boundaries, dependency locks, contribution process and local checks | Reproducible clean Windows build of headless and desktop targets, no GUI dependency in core. Approve CI budget separately. |
| 3 · Proposed | Import, stream selection, index, audio-clock playback, seek, compose and export | T01–03, T06 and T11 pass for declared profiles. Offline and CPU paths are usable. |
| 4 · Proposed | Nondestructive timeline, linked edits, history, markers, persistence, recovery and relink | T04, T07 and T08 pass. Reopen after forced interruption and compare exact edit decisions. |
| 5 · Proposed | Accessible desktop workspaces, source and program monitors, inspector, mixer and virtual timeline | Finish the first end-to-end scenario by mouse and keyboard. T13 and UI latency gates pass. |
| 6 · Proposed | Hardware decode/encode, compositor, proxy manager, prefetch, cancellation and threading | T05, T10 and T12 pass on documented hardware. Publish comparison against CPU output with memory and transfer traces. |
| 7 · Proposed | Advanced editing, audio, color, effects, interchange and extension ABI | Golden comparisons and compatibility tests per feature. Missing plugins preserve user data. |
| 8 · Proposed | Optional local analysis workers and reviewable edits | Offline parity without models. Verify rights, quality, cancellation and performance for each opt-in model. |
| 9 · Proposed | Installer, portable evaluation, updates, documentation, release and support | T09 and T13, clean VM, signed packages, rollback, SBOM, corresponding source and maintainer approval. |

Test identifiers refer to [validation scenarios](docs/TESTING_STRATEGY.md). Use Proposed, Planned, In progress, In review, Implemented, Tested, Released or Blocked on individual issues. Treat a feature as complete only with implementation, documentation and passing acceptance tests.

## Decision experiments before the rewrite

| Order | Experiment | Pass condition and consequence |
|---|---|---|
| P0 | Frame-to-sample reference | **Tested for the Python oracle only.** Reproduce the same boundary cases in each candidate implementation. |
| P1 | C++20 and Rust edit kernels, same 10k timeline | Replay identical commands and compare state, latency, peak memory, crash behavior, build and binding cost. Prefer one toolchain unless results justify two. |
| P2 | FFmpeg libraries, MLT and GES headless adapters | Same inputs, links, seek, transitions and range exports. Reject timing loss, opaque failure or inability to cancel. Compare maintenance effort. |
| P3 | Qt Quick and an alternative shell with native monitor | Measure 10k timeline, pointer-to-paint, resizing and mixed DPI during decode. Test a WebView only with native media transport. |
| P4 | D3D11 decode to monitor and export | Count copies and GPU fences, compare SDR and 10-bit output, force software fallback and device recovery. Try wgpu/D3D12 if justified. |
| P5 | Portable manifest and journal versus SQLite container | Crash and restore at every transition. Compare migration, diffability, clean shutdown, relink, corruption behavior and 10k open time. |
| P6 | Clean-machine packaging trial | Compare dependency graphs, license obligations, size and offline install. Reject hidden runtime downloads or unavailable corresponding source. |

**Open decisions** include primary language, toolkit, media backend, initial GPU API, persistence and supported first-release profiles. GPL-3.0-only and a public repository are settled. The [technical review](docs/TECHNOLOGY_BENCHMARK.md) and [proposed ADRs](docs/ARCHITECTURE_PROPOSAL.md) explain the alternatives.

**Phase 1 outcome.** P2, P4 and P5 have a recommendation. P3 passes except during live resize and at high display scale. P6 passes in an isolated folder on the same machine only. P1 keeps one C++ toolchain. See the [results](docs/PHASE_1_RESULTS.md).

## Feature order

P0 is required for a trustworthy first edit, P1 improves everyday work and P2 extends the editor. Effort estimates describe integration complexity rather than calendar time.

| Priority / effort | Feature group | Dependency | User value |
|---|---|---|---|
| P0 / high | Multitrack, split, trim, move, snap, ripple, groups, history, markers, In/Out, constant speed and reverse | Exact time, commands and intervals | Fast reversible cutting |
| P0 / high | Local import, metadata, VFR, timecode, missing media, stream selection, custom export and progress | Managed workers, indexes, muxing | Predictable delivery |
| P0 / high | AV synchronization, gain, pan, mute, solo, waveforms, post-mix meters and device selection | Audio clock and buses | Hear what will be exported |
| P0 / medium | Crop, fit/fill, facecam, masks for blur, text, SRT, fades and silence suggestions | Linked edits and composition | Edit screen captures and protect private content |
| P1 / high | Roll, slip, slide, keyframes, speed ramps, transitions and nested sequences | Source mapping and acyclic sequence graph | Precision and reuse |
| P1 / high | Hardware encoding, background queue, adaptive previews and optimized proxies | Capability probes and scheduler | Responsive large projects |
| P1 / high | EQ, compression, normalization, denoising, automation and LUFS | DSP latency and reference audio | Consistent dialogue |
| P1 / high | Blend modes, transforms, chroma key, LUTs, curves, correction, histogram, waveform and vectorscope | Managed color and effect graph | Reliable compositing and grading |
| P2 / high | Multicam, stabilization, tracking, advanced masks, GPU effects and optional node view | Sync groups, motion data, extension ABI | Complex production work |
| P2 / high | HDR, high bit depth, OCIO and editorial interchange via OTIO | Color pipeline and loss reports | Exchange and mastering |
| P2 / high | Captions, translation, scene detection, stems, speech cleanup, masks, object tracking, enhancement, interpolation, semantic search and text-guided edits | Isolated optional workers and model rights | Search and assisted editing under user control |

## Desktop design brief

Use a media bin and source monitor on the left, program monitor centrally, inspector on the right and a resizable timeline below. Provide dockable effects, mixer, scopes and saved workspaces. Include remappable shortcuts, context menus, drag and drop, visible focus, undo labels, nonmodal progress, cancellation and estimates only when meaningful.

Initial tokens for testing are dark canvas #17191D, panel #23272D, text #F1F4F7, accent #65C7FF and warning #FFBD66. Use system UI text at 14 logical pixels, tabular timecode, 4/8/16 spacing and original consistent outline icons with labels or accessible names. Provide hover, focus, active, selected, disabled, busy and error states with shape or text cues. Validate contrast, scaling and keyboard navigation. Limit nonessential motion to 120 ms and respect reduced motion. Add a light palette after the dark theme passes accessibility checks.

## Repository operations

Bootstrap main, then use short feature, fix, refactor, perf, docs and release branches with linked issues, Conventional Commits and focused pull requests. Require scope, test evidence, licensing and rollback notes. Plan branch protection and required checks once reproducible jobs exist. Use peer review where available and document maintainer self-review until more reviewers join. Do not introduce an impossible mandatory second reviewer.

Add contribution, conduct, support, maintainer, governance, security, changelog and agent guidance as responsibilities are established. Plan CODEOWNERS, bug and proposal templates, a PR checklist and pinned workflows. Use milestones by phase and labels for bug, enhancement, performance, architecture, documentation, security, GPU, audio, video, breaking change, help wanted and good first issue. Review dependency provenance and use private reporting for security findings.

Use semantic versioning for releases, independent schema versions and explicit import compatibility tables. Preserve older readers where support is declared. Document deprecations, breaking changes and tested migrations before release. Never silently overwrite an unsupported document.
