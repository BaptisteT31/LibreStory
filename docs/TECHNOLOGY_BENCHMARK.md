# LibreStory | Technology benchmark

**20 December 2026 · Comparative engineering review.** The tables describe initial design trade-offs. See [Windows trials](TRIALS.md) for measurements and unresolved gates. A framework cannot pass on reputation alone.

**Update, 22 December 2026.** The [phase 1 results](PHASE_1_RESULTS.md) compare persistent FFmpeg and MLT engines on one plan and test Qt Quick with 10,000 clips. They favor C++20, Qt Quick, direct FFmpeg and D3D11.

## Shortlist

Prioritize correctness and recovery, then seek latency, resource ceilings and maintainability for a small team. Keep identical inputs, decode settings and output quality across trials. The GPU path depends on surface ownership, buffer copies and synchronization more than on the host language.

| Stack | CPU, display and memory hypothesis | Safety and integration | Build, distribution and long-term cost | Recommendation |
|---|---|---|---|---|
| C++20 + Qt Quick/QML | Native control over decode queues and Qt render-thread integration. Keep per-frame work out of QML bindings. | Direct FFmpeg/MLT/OCIO access. Manual lifetime, ABI and thread risks require RAII, sanitizers and narrow adapters. | Mature desktop ecosystem and one native debugger. Package Qt modules and plugins explicitly, watch C++ ABI and module licenses. | First vertical slice. Reject if lifetime and recovery tests remain fragile. |
| Rust + native Slint | Native drawing, no browser process. Verify texture import, text, docking and accessibility under pressure. | Safe model ownership. C bindings still need audited unsafe code. Smaller pool of NLE-specific widgets. | Cargo plus native dependencies. Verify [Slint terms](https://slint.dev/pricing) for the chosen version and platform. | Alternative if Qt distribution or UI complexity dominates. |
| Rust + Qt/QML | Same theoretical display path as Qt/C++. Bridge cost depends on calls and payloads. | Keep model in Rust, pass deltas and opaque leases. Avoid per-frame callbacks into Rust via generated UI objects. | Two compilers, Qt tooling, bridge maintenance and coordinated debugging. | Trial only if a Rust model materially simplifies edit safety. |
| Rust + React + TypeScript + Tauri | Excellent for forms. WebView process memory, IPC and browser scheduling must be measured. Native display requires focus, DPI, overlay and resize coordination. | Keep media in native workers. Validate all IPC. TypeScript types do not validate runtime messages. | Large contributor pool. Cargo, Node, package locks and OS-specific [WebViews](https://github.com/tauri-apps/tauri-docs/blob/v2/src/content/docs/reference/webview-versions.md). | Try the same timeline workload before using for the main monitor. |
| Rust core + C++ media adapter | Bulk calls can keep frame data on device. Extra buffering at the boundary can increase RAM and latency. | Safe edit logic, C ABI for codecs. Device teardown and error ownership cross two runtimes. | Good access to native libraries. Highest debugging and build burden for a small team. | Require measured benefit before a mixed-language commitment. |
| C#/.NET + native engine | Productive Windows UI. Pinning, allocations and GC pauses require measurement. Keep device callback native. | Managed safety ends at native handles. Explicit lifetime and callback marshalling. | Self-contained runtime size, Windows-specific UI or a second portable toolkit. Audit runtime and third-party UI terms. | Windows alternative if team skills and packaging justify it. |
| C core + thin desktop client | Direct ABI, compact adapters and mature codec ecosystem. | Explicit allocation, errors and thread ownership across every edit path. | Broad portability, high review burden for complex shared state. | Prefer C for interchange and existing libraries, avoid a large new C object model. |

Use [Qt Quick scene graph](https://doc.qt.io/qt-6/qtquick-visualcanvas-scenegraph.html) and its [D3D11 integration example](https://doc.qt.io/QT-6/qtquick-scenegraph-d3d11underqml-example.html) as starting points. Measure GUI-thread stalls and render-thread waits independently. For a [Tauri process split](https://github.com/tauri-apps/tauri-docs/blob/v2/src/content/docs/concept/process-model.md), send edit commands and viewport changes, never JSON-encoded pixels or PCM. Test two monitors at mixed DPI, native overlays, drag capture, shortcuts and accessibility. An acceptable inspector does not qualify a video surface.

## GPU and codecs

| Candidate | Useful path | Cost or disqualifier to test |
|---|---|---|
| D3D11VA + D3D11/HLSL | First Windows decode and presentation experiment | Device compatibility, plane access, thread ownership, driver resets and hidden staging. |
| D3D12 Video + DirectX 12/HLSL | Explicit queues, heaps and barriers | Fence complexity and [D3D11-on-12](https://learn.microsoft.com/en-us/windows/win32/direct3d12/direct3d-11-on-12) overhead. Require a demonstrated advantage. |
| Vulkan + SPIR-V | Windows/Linux compute, graphics and external memory | Synchronization and format support differ by driver. Validate each external handle. |
| Metal + MSL | Native macOS route with VideoToolbox | Separate device and color test matrix. Require Apple hardware evidence. |
| WebGPU and native [wgpu](https://wgpu.rs/doc/wgpu/struct.Backends.html) + WGSL | Shared shader authoring and validation across backends | Browser and native device capabilities differ. Check external video textures, precision, compilation and loss recovery. |
| CUDA | Optional NVIDIA-specific analysis or filters | Vendor lock-in and SDK terms. Always keep an equivalent software path. |
| CPU SIMD | Deterministic reference, fallback and short jobs | Compare library paths, bandwidth, thread contention and thermal throttling. |

Probe exact codec, profile, level, chroma, resolution, decode, encode and session limits separately. Run an actual short encode and decode, then validate output. Candidates include [NVDEC/NVENC](https://developer.nvidia.com/video-codec-sdk), [Intel Quick Sync via oneVPL](https://github.com/intel/libvpl), [AMD AMF](https://github.com/GPUOpen-LibrariesAndSDKs/AMF), [VA-API](https://github.com/intel/libva) and [VideoToolbox](https://developer.apple.com/documentation/videotoolbox). Persist results by adapter and driver. Invalidate after updates and loss. A listed encoder is insufficient. Report when fallback changes delivery quality or settings.

## Upstream implementation review

Links point to sampled files on moving branches. The adjacent eight characters identify the observed Git blob. The activity column spans the ten most recent commits returned by GitHub at review time, UTC, with the newest commit linked. It describes repository activity including merges, rather than release cadence or guaranteed support. GES shares the GStreamer sample. The observations concern specific seams, not full code audits or measured performance. License labels are screening hints for subsequent per-build review.

| Source and blob | Ten-commit window | Mechanism worth testing | Limitation and adoption cost |
|---|---|---|---|
| [Kdenlive](https://github.com/KDE/kdenlive/blob/master/src/timeline2/model/timelinemodel.cpp#L839) · `3aea504e` | 2026-12-19 → [2026-12-20](https://github.com/KDE/kdenlive/commit/aa7c5195e6a92a5aff354e42eb8e760ff5ba57c4) | Clip moves coordinate track operations and undo. Use grouped validation and rollback. | Large, coupled model. Study invariants, avoid a Qt-dependent edit domain. GPL family. |
| [Shotcut](https://github.com/mltframework/shotcut/blob/master/src/mltcontroller.cpp#L344) · `7325880c` | 2026-12-16 → [2026-12-20](https://github.com/mltframework/shotcut/commit/270251f96dabee689d995439e1e3b8787633a602) | Seeking the producer purges the consumer. Tag and flush a generation on seek. | Useful integration precedent. Global controller state would hinder parallel sessions. GPL family. |
| [MLT](https://github.com/mltframework/mlt/blob/master/src/framework/mlt_tractor.c#L444) · `66c95114` | 2026-12-16 → [2026-12-20](https://github.com/mltframework/mlt/commit/bcc87f715b683995816cb3772daa16689446d2b4) | Tractor harvests track frames lazily. Test this established composition backend. | Check frame-grid assumptions, audio cuts, installed modules and CPU copies. LGPL core, audit modules. |
| [Olive](https://github.com/olive-editor/olive/blob/master/app/render/renderprocessor.cpp#L157) · `05a79b8c` | 2024-12-04 → [2024-12-05](https://github.com/olive-editor/olive/commit/7e0e94abf6610026aebb9ddce8564c39522fac6e) | Render tickets and rational frame lengths separate requests from outputs. | Good conceptual separation. Old sampled activity raises support risk. Reference only, GPL family. |
| [Blender VSE](https://github.com/blender/blender/blob/main/source/blender/sequencer/intern/render.cc#L819) · `e005abea` | 2026-12-20 → [2026-12-20](https://github.com/blender/blender/commit/195c276d8e49e59be8c0080eae250616ea78c938) | Raw source cache and prefetch context suggest distinct cache tiers. | Mature integrated renderer with host dependencies. Borrow policy only. GPL family. |
| [OpenShot](https://github.com/OpenShot/libopenshot/blob/develop/src/Timeline.cpp#L1077) · `7a7e902d` | 2026-12-05 → [2026-12-08](https://github.com/OpenShot/libopenshot/commit/714dac60dd02a1c384867b5c0675753f717b6c67) | Timeline GetFrame consults final cache. Compare frame mapping and reuse. | Measure cache contention and memory before adoption. LGPL-3.0-or-later file. |
| [FFmpeg](https://github.com/FFmpeg/FFmpeg/blob/master/doc/examples/hw_decode.c#L85) · `7ecb70b1` | 2026-12-20 → [2026-12-20](https://github.com/FFmpeg/FFmpeg/commit/a65ff46877850723f495729e8a9009b3d8788202) | Send/receive decoding and explicit GPU-to-host transfer expose copy boundaries. | Primary codec candidate. Requires time, IO, ownership and build-policy adapters. Configuration-dependent license. |
| [GStreamer](https://github.com/GStreamer/gstreamer/blob/main/subprojects/gstreamer/gst/gstpipeline.c#L682) · `e187b779` | 2026-12-18 → [2026-12-19](https://github.com/GStreamer/gstreamer/commit/46ac40e2df22a583f595e16825348a04f7f2ef9a) | Pipeline latency calculation and clock selection separate timing from UI. | Mature playback candidate. Measure queue latency, plugin discovery and Windows deployment. LGPL core. |
| [OpenTimelineIO](https://github.com/AcademySoftwareFoundation/OpenTimelineIO/blob/main/src/opentimelineio/clip.cpp#L31) · `a2e8acce` | 2026-11-25 → [2026-12-18](https://github.com/AcademySoftwareFoundation/OpenTimelineIO/commit/8d601ce3c8591942306ffb65d46acddec9c6fb7b) | Named media references decouple editorial identity from asset location. | Interchange adapter only. Document effect loss and test relinks. Apache-2.0 file. |
| [OpenColorIO](https://github.com/AcademySoftwareFoundation/OpenColorIO/blob/main/src/OpenColorIO/Processor.cpp#L188) · `ea4b441c` | 2026-09-29 → [2026-12-11](https://github.com/AcademySoftwareFoundation/OpenColorIO/commit/056325d88424627381572baa039c297ec9411de3) | One processor exposes CPU and GPU transforms for parity testing. | Candidate for managed color. Pin config and LUT provenance separately. BSD-3-Clause file. |
| [OpenImageIO](https://github.com/AcademySoftwareFoundation/OpenImageIO/blob/main/src/libtexture/imagecache.cpp#L1820) · `0cb55907` | 2026-12-15 → [2026-12-18](https://github.com/AcademySoftwareFoundation/OpenImageIO/commit/885a06cc4f057234b70c5e623d6f32a1ebbb5ac5) | Tile eviction and memory accounting inform still-image caching. | Consider for large image sequences. Added codecs and binary footprint require review. Apache-2.0 file. |
| [OpenFX](https://github.com/AcademySoftwareFoundation/openfx/blob/main/include/ofxImageEffect.h#L786) · `4eab54a6` | 2026-12-10 → [2026-12-16](https://github.com/AcademySoftwareFoundation/openfx/commit/51de5a7e26d2e1c47c14fa28785a5216158d2199) | Render thread safety and regions of interest are explicit host contracts. | Mature extension interface with expensive host conformance. Defer. BSD-3-Clause header, separate plugins. |
| [wgpu](https://github.com/gfx-rs/wgpu/blob/trunk/wgpu/src/api/device.rs#L871) · `ca32f0da` | 2026-12-12 → [2026-12-18](https://github.com/gfx-rs/wgpu/commit/cf742e1dc3c66830644fee5e7ce2b97712ecc64a) | Device-loss callback and explicit polling make recovery testable. | Rust GPU candidate. Measure decoder import and synchronization per backend. MIT or Apache-2.0. |
| [libplacebo](https://github.com/haasn/libplacebo/blob/master/src/renderer.c#L4087) · `a1397c86` | 2026-12-16 → [2026-12-17](https://github.com/haasn/libplacebo/commit/4cae5a1bdc32084b4757eca9906433d56f3aa3d4) | Frame mixing and scaling passes offer a video-specific GPU reference. | Candidate for scaling and tone mapping. Budget extra interop and backend work. LGPL-2.1-or-later file. |
| [mpv](https://github.com/mpv-player/mpv/blob/master/include/mpv/render.h#L34) · `d55135a2` | 2026-12-16 → [2026-12-19](https://github.com/mpv-player/mpv/commit/ec87451370bfe19ad36976bc27658cce1648828d) | An update callback decouples redraw requests from rendering. | Useful source-monitor reference, limited as a multitrack editor. Review exact GPL/LGPL build. |
| [OBS Studio](https://github.com/obsproject/obs-studio/blob/master/libobs/obs-video.c#L421) · `13c22cbe` | 2026-12-16 → [2026-12-18](https://github.com/obsproject/obs-studio/commit/8057a2e642bd3700d3ace9dce987e12d3c99b0b8) | Staging and GPU encoder queues separate readback from encoding. | Learn queue ownership and overload policy. Live capture has different drop rules. GPL family. |
| [Audacity](https://github.com/audacity/audacity/blob/master/au3/libraries/au3-project-file-io/ProjectFileIO.cpp#L1850) · `a810da7f` | 2026-12-17 → [2026-12-18](https://github.com/audacity/audacity/commit/be52ddb01954c54b57c7229a5267a245f053e8f0) | Project autosave and checkpoint handling illustrate recovery ordering. | Study crash recovery and disk pressure. Avoid importing its full project stack. GPL family. |
| [GES](https://github.com/GStreamer/gstreamer/blob/main/subprojects/gst-editing-services/ges/ges-timeline.c#L3072) · `070321d1` | 2026-12-18 → [2026-12-19](https://github.com/GStreamer/gstreamer/commit/46ac40e2df22a583f595e16825348a04f7f2ef9a) | Timeline commit synchronizes graph changes. Compare batched edits against native transactions. | Same repository as GStreamer. Measure seek after mutation, adapter complexity and effect round trips. LGPL family. |

## Backend decision experiment

Implement one import, seek, edit and export adapter per viable backend. Test libav directly, [MLT](https://www.mltframework.org/) and [GES](https://gstreamer.freedesktop.org/documentation/gst-editing-services/gestimeline.html). Record correctness first, then time to first frame, p95 seek, sustained frame delivery, private memory, GPU transfer bytes, install size, build steps and adapter complexity. Include seek while mutating a track, a missing stream and clean shutdown. Reject silent timing changes, missing audio routing, stale frames or unsupported packaging. If equivalent, prefer the implementation with fewer custom timing and lifetime responsibilities.

## Professional workflow references

These are observable editing behaviors. The private implementation of each product is outside this review.

| Reference | Design implication for LibreStory | Test |
|---|---|---|
| [Premiere source and program monitors](https://helpx.adobe.com/premiere/desktop/get-started/source-and-program-monitor-adjustments/about-source-monitor-and-program-monitor.html) | Separate source selection from sequence playback. Keep two independent ranges and transport states. | Mark a source range while the program playhead remains at a cut. Insert exactly the selected range. |
| [DaVinci Resolve Cut page](https://www.blackmagicdesign.com/products/davinciresolve/cut) | Evaluate an overview and a detailed trim view backed by one timeline model. | Navigate a two-hour sequence, adjust one frame and undo without losing the overview position. |
| [VEGAS Pro sync links](https://help.magix-hub.com/video/vegas/23/en/content/topics/7-edit/using_sync_links.htm) and [event groups](https://help.magix-hub.com/video/vegas/23/en/content/topics/7-edit/group.htm) | Distinguish symmetric grouping from a dependent overlay following its parent. Make the active rule visible. | Move a recording with its face camera, then reposition only the overlay. Verify ripple and split membership separately. |

## Optional local analysis

| Tool | Proposed use | Gate before adoption |
|---|---|---|
| [whisper.cpp](https://github.com/ggml-org/whisper.cpp) | Local speech timing and editable captions. In use with a Parakeet model, see below | Word error and cue timing on consented multilingual clips. Translation needs a separately assessed language path. |
| [ONNX Runtime](https://github.com/microsoft/onnxruntime) | Shared inference interface | Operator support, provider fallback, model load time, peak VRAM and redistribution. |
| [OpenCV](https://github.com/opencv/opencv) | Scene detection, tracking and stabilization baseline | False cuts on fades, drift and CPU cost before neural alternatives. |
| [SAM](https://github.com/facebookresearch/segment-anything) | Prompted masks | Temporal consistency and manual correction, no assumption of video tracking. |
| [Demucs](https://github.com/facebookresearch/demucs) and [DeepFilterNet](https://github.com/Rikorose/DeepFilterNet) | Stems and speech denoising | Evaluate maintenance, bleed, latency, artifacts, checkpoints and channel support separately. |
| [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN) and [RIFE](https://github.com/hzwer/ECCV2022-RIFE) | Upscaling and frame interpolation | Test text distortion, motion boundaries, cuts, flicker, tile seams and VRAM. |
| [CLIP](https://github.com/openai/CLIP) | Local semantic search | Measure recall, index size and deletion. Keep embeddings private. |

Subtitles from speech use Parakeet TDT 0.6B v3 and not Whisper. Both ran in whisper.cpp 1.9.6 on 8 threads of a Core Ultra 9 185H, without a GPU. The test was a French text of 264 words, said by the voice of Windows:

| Sound | Parakeet v3, 8 bits | Whisper large-v3-turbo, 5 bits, with Silero |
|---|---:|---:|
| Normal voice, 102 s | 0.4 % wrong in 11 s | 10.6 % wrong in 54 s |
| Fast voice, 66 s | 0.0 % wrong in 9 s | 2.7 % wrong in 56 s |
| Fast voice with a little noise, 66 s | 0.4 % wrong in 10 s | 10.2 % wrong in 51 s |

Whisper left out whole sentences. Noise as loud as the voice raised the errors of Parakeet to 5.3 %. It wrote nothing for silence or tones. The start of a word is 0.03 s late in the median and within 0.31 s for each of 250 words. A computer voice is easier than a person, so this compares the models and does not promise these errors. Real voices in several languages still have to be tried.

Start with deterministic silence detection. AI jobs return timestamped suggestions for review. A text request may propose a typed edit plan, never arbitrary shell execution. Download models only on demand with provenance and hashes. The editor must start, edit and export without them.
