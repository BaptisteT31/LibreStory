# LibreStory | Risk register

**Initial assessment.** Likelihood and impact are ordinal estimates from 1 (low) to 3 (high). Score is their product. A score of 9 blocks the affected milestone. Scores of 6 require a tested mitigation before adoption. Scores of 4 or below require monitoring. Any unresolved data-loss, unsafe distribution or security issue overrides the score.

**After phase 1.** Scores stay unchanged until production code passes the same gates. The [results](PHASE_1_RESULTS.md) give this evidence.

| Risk | Evidence | Still open |
|---|---|---|
| R01, R02 | Journal prototype survives every write boundary, disk full, truncation and process kills | Power loss, network and synchronized folders, antivirus locks |
| R03, R04 | One plan is exact on two engines. VFR and trimmed inputs seek exactly | Negative-origin containers, physical A/V output, long camera footage |
| R05, R07 | 10,000 clips meet the input budget during 4K decode and across two display scales | Live resize, scale above 175 %, keyboard, IME, screen reader, four-hour soak |
| R08, R09 | No CPU copies in the monitor path. A simulated loss releases every resource and reaches the CPU proxy | AMD, driver-forced loss, 3.6 to 4.2 GiB of private memory with standby decoders |
| R12, R13 | Runtime closure is complete, offline and isolated | Clean VM, two C runtimes in one process, jbigkit terms, reduced FFmpeg, source bundle |
| R14 | Cache keys, leases and byte bound pass with planted defects detected | Same-path source replacement in a real project |

The maintainer owns release decisions. Domain owners below are roles to assign, not staffed teams. Reassess after each experiment, backend change and dependency upgrade. Record evidence and residual score before closing an item.

| ID / owner | Failure | L × I | Prevention | Fallback | Validation gate |
|---|---|---:|---|---|---|
| R01 Project | Opening, autosave or crash destroys edits | 3 × 3 = 9 | Stage changes, dirty prompt, per-document journal, atomic replace | Previous verified snapshot and read-only recovery | Kill at every write boundary, simulate disk full and cancelled Save As |
| R02 Project | Newer fields or missing files silently disappear | 3 × 3 = 9 | Version gates, offline assets, migration report | Refuse overwrite, import copy only | Future schema, duplicate IDs and moved media retain source bytes |
| R03 Engine | Direct playback differs from export | 3 × 3 = 9 | One plan and routing evaluator | Disable unproven fast path | Compare gaps, stacked titles, pan, gain, mute, solo, reverse and fades |
| R04 Timing | Fractional rates, VFR or audio buffers cause drift | 3 × 3 = 9 | Rational clocks, absolute sample boundaries, latency compensation | Indexed proxy with original timestamp map | One-hour flash and impulse trace, seek across discontinuities |
| R05 Edit | Large timelines exhaust history memory or freeze UI | 3 × 3 = 9 | Delta history, indexes, virtualization, byte limits | Evict old checkpoints with notice | 10k clips, 100 edits, 4 h soak and memory traces |
| R06 Render | Long filter commands prevent export | 3 × 3 = 9 | Structured plans via worker handles, bounded source sets | Segment at validated boundaries with overlap state | 10k cuts and long paths, compare frames and samples at joins |
| R07 UI | WebView IPC, overlays and mixed DPI harm interaction | 2 × 3 = 6 | Keep pixels native, batch diffs, measure end-to-end | Native shell | Rapid resize, IME, focus, second display, keyboard and screen reader |
| R08 GPU | Decode, UI and encode surfaces force hidden copies | 3 × 2 = 6 | Same adapter, negotiated formats, explicit fences | Bounded staging buffer and lower preview scale | Trace transfer bytes, stalls and adapter identity per frame |
| R09 GPU | Driver loss or vendor-specific codec failure | 2 × 3 = 6 | Real probes, queue isolation, device recreation | Software decode and encode, warn on profile changes | NVIDIA, Intel, AMD and CPU matrix with device-loss injection |
| R10 Native | C/C++/Rust lifetime or ABI error | 2 × 3 = 6 | Opaque handles, allocator pairing, narrow ABI and ownership review | Remove bridge or isolate in worker | Sanitizers, shutdown under load, ABI version mismatch |
| R11 Security | Untrusted files consume resources or reach external locations | 2 × 3 = 6 | File broker, sandbox, protocol allowlist and quotas | Stop worker, offline media | Controlled malformed corpus, expired jobs, denial tests in isolated lab |
| R12 Supply | Abandoned dependency or incompatible API blocks updates | 2 × 3 = 6 | Pin versions, maintain adapters, check maintenance and advisories | Revert pinned update or switch adapter | Rebuild previous lock set and rehearse upgrade |
| R13 Legal | Codec, model, asset or dependency rights prevent release | 2 × 3 = 6 | Provenance, SBOM, license review and patent assessment | Omit feature or affected distribution | Verify source bundle and notices per platform |
| R14 Cache | Stale or partial entries, full disk or large reverse jobs | 3 × 2 = 6 | Generation IDs, leases, windowed reversal, quotas, temp publish | Bypass cache and rebuild | Replace same-path source, cancel, exhaust quota, retain active artifacts |
| R15 Audio | Audio callback stalls or device changes interrupt transport | 2 × 3 = 6 | Preallocated ring, no blocking, clock handover | Pause and reselect device | Hot unplug, buffer changes, underruns under export load |
| R16 Color | SDR conversion loses HDR, alpha or chroma detail | 2 × 3 = 6 | Explicit color metadata and high precision working format | Reject unsupported export or offer labeled SDR transform | Ramps, alpha edges, legal/full range, monitor profile changes |
| R17 Extensions | Plugin or model crashes, leaks media or monopolizes VRAM | 2 × 3 = 6 | Opt-in workers, resource limits and local-only defaults | Disable extension and preserve settings | Load without plugin, interrupt inference, verify offline operation |
| R18 Maintenance | Too many runtimes exceed contributor capacity | 3 × 2 = 6 | One initial toolchain, bounded milestones, ADRs | Remove secondary stack, defer optional features | Fresh build on clean machine and contributor walkthrough |
| R19 Release | Update corrupts install or user configuration | 2 × 3 = 6 | Signed staged packages, separate writable data | Restore previous build and compatible settings | Interrupted update, downgrade and uninstall with user data preserved |
| R20 Identity | Similar product name causes confusion | 2 × 2 = 4 | Distinct artwork and name review before marketing | Pause branded release pending review | Record registry and marketplace checks for target territories |

The [test matrix](TESTING_STRATEGY.md) and [roadmap](../ROADMAP.md) define the evidence required at each gate.
