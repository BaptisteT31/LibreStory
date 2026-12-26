# LibreStory | License and provenance

**Decision accepted — GNU General Public License version 3 only (GPL-3.0-only).** The [license text](../LICENSE) comes from the [SPDX license data](https://github.com/spdx/license-list-data/blob/main/text/GPL-3.0-only.txt). Use `SPDX-License-Identifier: GPL-3.0-only` for original source. No automatic upgrade to later GPL versions is granted.

This is an engineering checklist. A legal review of the actual distribution, rights holders, territories and third-party terms is still required before shipping binaries.

## Alternatives considered

| License | Effect on downstream use | Implication |
|---|---|---|
| [MIT](https://opensource.org/license/mit) | Permissive with notice retention | Allows proprietary forks. No express patent grant in the standard text. |
| [Apache-2.0](https://www.apache.org/licenses/LICENSE-2.0.html) | Permissive, express patent terms, change notices and applicable NOTICE obligations | Useful for dependencies, with attribution carried forward. |
| [MPL-2.0](https://www.mozilla.org/en-US/MPL/2.0/FAQ/) | File-level copyleft | Check secondary-license eligibility and notices before combining with GPL code. |
| [LGPL-3.0](https://opensource.org/license/lgpl-3-0) | Library copyleft with combined-work conditions | Good library option where users can replace or relink the covered library. |
| [GPL-3.0](https://opensource.org/license/gpl-3-0) | Strong copyleft on distribution of covered combined works | Chosen for the editor. Preserve notices, provide license and corresponding source under applicable terms, including required build scripts. Assess installation information for applicable user products. |
| AGPL family | Additional network-use obligations in relevant cases | No hosted service required. Escalate proposed combinations for separate review. |

Ordinary video output is not automatically licensed under the GPL merely because the editor created it. Footage, fonts, bundled templates and embedded content retain their own rights. Do not copy previously developed code without confirming copyright ownership, contribution terms and third-party provenance.

## Dependency admission matrix

Each row is a preliminary policy for a candidate. Nothing in this table means the library ships today. Check exact version, patches, transitive components, optional modules, build flags and distribution channel. Keep original copyright and license notices even for GPL-compatible components.

| Input | Screening result for this GPLv3-only project | Release action |
|---|---|---|
| Original contributions | Accept explicit GPL-3.0-only grants | Require contributor authority and provenance. Do not silently relicense outside submissions. |
| MIT, BSD-2/3, Apache-2.0 | Generally compatible under retained terms | Include notices. Check patent, attribution, modification and bundled resource requirements. |
| GPL-2.0-only | Block linked combination absent exception or additional grant | Replace or obtain permission. GPL-2.0-or-later can instead allow a v3 choice. |
| [Qt](https://www.qt.io/development/open-source-lgpl-obligations) | Candidate modules may offer GPLv3 or LGPLv3. Other terms vary. | Record chosen route per module, including QML imports, platform plugins, codecs and tools. |
| [PyQt6](https://www.riverbankcomputing.com/software/pyqt/intro/) | GPLv3 or commercial. Relevant only to historical testing. | Keep separate from runtime. Check Qt and bundled libraries independently. |
| [FFmpeg](https://www.ffmpeg.org/legal.html) | LGPL base with options that change licensing. Conditional for each build. | Archive configure flags, patches, exact sources and notices. Reject --enable-nonfree redistribution. Inspect external x264/x265, hardware SDKs and all optional filters separately. |
| MLT, GStreamer, GES, libopenshot, libplacebo | LGPL-family candidates with per-module variations | Review plugins and linked codecs. Record static vs shared and chosen license versions. |
| OTIO, OCIO, OIIO, OpenFX headers and wgpu | Permissive candidates based on sampled files and project terms | Verify pinned release files, bundled libraries, color configuration and extension licenses separately. |
| [mpv](https://github.com/mpv-player/mpv/blob/master/Copyright) | Build-dependent GPL/LGPL | Inspect every enabled component. Avoid an additional playback stack unless it passes fidelity gates. |
| [Slint](https://slint.dev/pricing), Tauri, React and .NET | Alternative shells only | Pin the exact offer and version. Review generated code, web runtime, fonts, packaging tools and dependency tree. |
| External editors and proprietary SDKs | Reference materials only | Reimplement behavior independently. No inherited logos, icons, binaries, layouts or copied source. Review redistributable runtime terms. |

## Dependencies in use

| Component | Version | Terms chosen | Notes |
|---|---|---|---|
| [FFmpeg](https://ffmpeg.org/) | 9.1, unmodified | LGPL 2.1 or later | Built by `scripts/build_ffmpeg.sh`, which records the flags. The editor uses the shared libraries. The media process contains the static ones, so a release must offer the source of LibreStory and of FFmpeg, which allows to link it again. No GPL or nonfree part and no external codec library. H.264, HEVC and AAC patents still need a review before distribution. One library needs `libwinpthread-1.dll` from the MinGW-w64 runtime, whose notice must ship with it. |
| [whisper.cpp](https://github.com/ggml-org/whisper.cpp) with ggml | 1.9.6, unmodified | MIT | Built by `scripts/build_speech.sh`. Only the speech process contains it. Its notice must ship with that program. |
| [Parakeet TDT 0.6B v3](https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3) by NVIDIA | 8-bit [conversion](https://huggingface.co/ggml-org/parakeet-GGUF) by ggml-org | CC BY 4.0 for the weights | Not in the repository. The person downloads it. A package that contains it must name NVIDIA, the license and the conversion. The page of the conversion says MIT, which does not replace the terms of the weights. |
| [NASM](https://www.nasm.us/) | 2.16.03 | BSD-2-Clause | Build tool only. Not distributed. |
| [Qt](https://www.qt.io/) | 6.8.1 | To be recorded per module before distribution | Used by the desktop window. |

## Distribution controls

- **Linkage.** Dynamic linking does not automatically remove copyleft obligations. For an LGPL route, document replacement and reverse-engineering rights for debugging modifications. Static linkage can require relinkable objects or an equivalent compliant mechanism. For GPL-covered combinations supply complete corresponding source. A separate process is not a blanket legal exception.
- **Codecs.** Software copyright and patent permissions are separate. Evaluate H.264, HEVC, AAC and other delivered profiles by jurisdiction, product and distribution model. A device encoder or installed codec does not settle rights. Disable unresolved packaging options.
- **AI.** Record runtime, model, weights, dataset restrictions, permitted uses and download terms independently. Never assume a code license covers weights. Block unverified redistribution and keep analysis optional.
- **Assets.** Use original or explicitly licensed fonts, icons, LUTs, test clips and audio. Keep evidence for every asset. Generate test patterns locally. Exclude customer footage and workstation data.
- **Name.** A repository name is not trademark clearance. Check [WIPO](https://www.wipo.int/en/web/global-brand-database), [TMview](https://www.tmdn.org/tmview/) and the relevant national registers for spelling, similar marks and product categories before promoting binaries. Document any review and residual risks.
- **Release.** For each signed build publish a source archive matching the binary, build instructions, modifications, notices, license texts, SBOM, checksums and verification instructions. Keep a reproducible manifest of compiler, dependencies, flags and provenance. Stop a release if any required right, attribution or source package is missing.

See the [source review](TECHNOLOGY_BENCHMARK.md) for individual file evidence. Licensing of a sampled file alone cannot qualify its dependency tree.
