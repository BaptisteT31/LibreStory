# LibreStory | Architecture proposal

**Proposed · Windows first · Recommendation ready, owner decision pending**

The [phase 1 results](PHASE_1_RESULTS.md) support a recommendation for each record below. Nothing here is accepted until the owner approves it, except ADR 006.

Start with one falsifiable scenario. Import a screen recording with linked sound, crop a face camera onto a second track, remove a silence, split and undo, move a title across the cut, save, reopen and export. Compare frames and audio against the same edit evaluated headlessly. This touches timing, linking, decoding, composition, persistence and recovery before a full editor is built.

## Candidate design

Use one C++20 toolchain. A headless core owns the timeline, commands and immutable plans. A media engine calls the FFmpeg libraries directly. A thin Qt Quick shell shows D3D11 surfaces. MLT stays outside the product as a comparison engine in tests. The core and the CPU evaluator run without Qt or a GPU.

Four measured rules shape the engine:

1. Drain the decoder after every flush and verify the returned timestamp. Bound attempts, pictures and time per request.
2. Prepare known jumps on a standby decoder and pace that work. A decode burst delays the presentation queued behind it on the shared D3D11 context.
3. Key cached pictures by source, frame, crop, size, color and device generation. Count leased textures inside the byte bound.
4. Register the interface and render threads for multimedia scheduling during playback, and follow the device clock at 1 ms resolution.

```mermaid
flowchart TD
    UI[Desktop shell] -->|commands| E[Edit session]
    CLI[Headless runner] --> E
    E -->|validated changes| P[Project store and journal]
    E -->|immutable revision| G[Plan compiler]
    G --> S[Deadline scheduler]
    S --> D[Restricted media workers]
    D --> V[Video effects and compositor]
    D --> A[Audio graph]
    A -->|device clock| S
    V --> M[Program monitor]
    A --> O[Audio output]
    V --> X[Export encoder and muxer]
    A --> X
    S <--> C[Bounded caches]
    J[Optional analysis workers] -->|reviewable suggestions| E
```

| Boundary | Owns | Contract |
|---|---|---|
| Edit session | Sequences, track IDs, clip identities, groups, constraints, undo and selection references | A command carries base revision, operation and IDs. Validate all linked members, produce inverse delta and dirty intervals or reject without mutation. |
| Project store | Versioned documents, backups, crash journal, relinking and migrations | Parse into staging, reject unsafe paths and unsupported versions, resolve offline assets, then swap atomically. |
| Media service | Probe, index, demux, decode, resample and encode adapters | Accept brokered file handles and stream IDs. Return typed errors, timestamps, color metadata and leases on immutable buffers. |
| Compiler | Map timeline ranges into source spans, blend order and per-track routing | Emit the same plan for preview and export. A quality policy selects proxy, output resolution and allowed approximations. |
| Scheduler | Queues, deadlines, cancellation, generation numbers and backpressure | Play, scrub and offline export consume separate cursors. No waiting on a worker from the UI or audio callback. |
| Video and color | Crop, geometry, masks, compositing, transfer functions and display transform | Declare primaries, range, matrix, transfer, alpha mode and bit depth. Convert to linear working light for blending. Dither once at output. |
| Audio | Source mapping, pan law, gain, mute, solo, buses, automation, meter and output device | Process float blocks, include filter latency, align sample ranges, meter after the mix. No locks, IO or allocation in the callback. |
| Cache | Packet, frame, waveform, thumbnail, proxy and render caches | Identity includes source fingerprint, stream, exact range, effect parameters, color config, quality and engine version. Pin in-use entries, evict by bytes. |
| System | Logging, capability probes, crash handling, settings and updates | Explicit diagnostics with redaction, no required telemetry. Binaries, settings, project data and disposable cache use distinct roots. |
| Extensions | Versioned effect descriptors and optional local AI jobs | External workers have time and memory limits. The base editor opens offline without plugins, weights or accounts. |

## Internal contract sketch

- `apply(base, command) → ChangeSet | Conflict | InvalidEdit`. The successful result includes a new revision, inverse patch, changed IDs and affected half-open time ranges. One drag creates one undoable change.
- `compile(snapshot, range, policy) → Plan | Unsupported`. The plan includes required handles, track order, audio routing, color pipeline and resource estimates. A gap yields black and silence. Missing media stays visibly offline.
- `request(plan, pts, generation, deadline) → FrameLease | Late | Cancelled | DecodeError`. Release by explicit lease completion and GPU fence. A stale completion may populate the keyed cache but cannot replace the monitor.
- `render(plan, destination, stopToken) → VerifiedOutput | Failure`. Use a unique sibling temporary file, validate with an independent probe, then replace only after authorization. Export pins a snapshot and reads originals. Never truncate the destination on cancellation.
- A C interface uses opaque handles, fixed-width scalars, explicit buffer lengths and versioned structures. Free memory on the allocating side. Translate exceptions and panics before crossing boundaries. Keep Qt types, C++ STL containers and borrowed pointers out of worker messages.

## Time, storage and recovery

Represent source PTS as a signed integer plus rational time base. Store exact project frame rate, sample rate and source origin. Use checked wide intermediates for rescaling. Decode in packet order, present by PTS. Seek to a prior random access point and decode forward. For VFR use the actual presentation interval, retaining gaps, negative origins and discontinuity metadata. Use an explicit policy for duplicate or missing timestamps.

Evaluate edits as [start, end). Map absolute boundaries to samples once, nearest with ties upward for nonnegative timeline positions. Reverse maps the source interval before sampling. The [reference experiment](../experiments/timebase.py) covers boundary arithmetic. It does not decode media. Audio device position minus measured buffering drives playback. Pause and seek flush the old generation. Offline export advances by output frame and sample count without dropping frames.

Proposed storage is a versioned UTF-8 manifest plus a separate transactional recovery journal. Include document UUID, schema, revision, relative asset locators, stream selections, fingerprints, sequence IDs, tracks, clips, markers, links and effect versions. Keep thumbnails and rebuildable indexes outside the manifest. Use an append-only sequence with checksums and periodic snapshots. Preserve a previous valid generation, flush before replace, and test filesystem guarantees. On opening, validate primary and recovery candidates independently. Never auto-save over a future schema. Benchmark SQLite for journal and index workloads before committing to a database file format.

## Display and process boundary

On Windows first test D3D11VA decode and a D3D11 Qt Quick surface on the same adapter. Verify device identity, NV12/P010 plane views, texture sharing, render-thread ownership and fences. Try a brokered shared texture only where device isolation permits it. Otherwise transfer a bounded software frame into a staging pool. D3D12, Vulkan, Metal and wgpu are separate experiments. Never assume one API can import another API's decoder textures. CPU reference composition remains available.

Use capability-limited workers for probes and untrusted input. A process alone does not restrict filesystem access. Test [AppContainer isolation](https://learn.microsoft.com/en-us/windows/win32/secauthz/appcontainer-isolation), [Job Objects](https://learn.microsoft.com/en-us/windows/win32/procthread/job-objects), explicit handle inheritance, protocol allowlists and budgets. Treat hardware access as an independent capability. If isolation prevents a driver path, keep software decode or use a reviewed broker. A failed worker cannot own the user's only project copy.

## Proposed architecture decision records

| ADR | Status and recommendation | Preferred option and consequence | Reject or revisit when |
|---|---|---|---|
| 001 | Proposed, recommend | Pure timeline model, commands and immutable render plans. Additional compiler work buys one edit contract. | A tested framework represents every reference edit without lossy round trips. |
| 002 | Proposed, recommend | C++20 and Qt Quick, one toolchain and one C runtime. One debugger and direct Qt access, with explicit lifetime review. | High display scale or live resize cannot be brought within budget. Rust ownership model materially improves implementation safety at acceptable FFI and packaging cost. |
| 003 | Proposed, recommend | FFmpeg libraries called directly behind a versioned adapter. MLT remains a test oracle. GES is rejected for now. | Effects or audio work needs a framework, and it passes the same fixtures, cancellation and install gates with less custom code. |
| 004 | Proposed, recommend D3D11, keep standby decoders experimental | D3D11VA and D3D11 on Windows with a CPU oracle and proxy route. Standby decoders fix sustained playback but cost about 1.5 GiB. | Memory cannot be reduced, AMD fails, or a forced driver loss does not recover. Device loss, copy or driver tests fail, or another backend passes with lower effort. |
| 005 | Proposed, recommend | Portable manifest and independent checksummed journal. SQLite only for rebuildable indexes. | Power-loss tests, recovery, large-document or migration tests favor a transactional container. |
| 006 | Accepted | GPL-3.0-only for original project contributions. | Changes require a new rights and contributor review. See [license analysis](LICENSE_ANALYSIS.md). |

## Repository plan

Current files document research. Create the following directories as code lands, each with a test owner.

```text
apps/desktop/             Qt shell, workspace layouts and accessibility
apps/headless/            deterministic plan inspection and export
core/{time,edit,project}/ value types, edit transactions and storage
engine/{media,audio,video,color,effects,cache,scheduler}/
platform/{windows,linux,macos}/ devices, sandbox and packaging
workers/{media,plugins,analysis}/ bounded service entry points
sdk/                      versioned extension ABI and examples
tests/{fixtures,golden,integration,e2e,fuzz}/
experiments/              isolated feasibility checks
benchmarks/               workloads, traces and approved summaries
scripts/                  bootstrap, dependency verification and release
docs/{architecture,adr,development,user-guide,benchmarks}/
.github/{ISSUE_TEMPLATE,workflows}/
```

Keep the headless target free of GUI dependencies. Enforce layering with build targets and a CI dependency check. Promote records into individual ADRs when accepted, with rationale, validation evidence and superseded decisions. See [roadmap](../ROADMAP.md) for gates.
