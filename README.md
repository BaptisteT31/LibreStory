# LibreStory

LibreStory is an open-source, Windows-first project to build a desktop non-linear video editor. Its first editing workflow will be cutting a screen recording while keeping the microphone, face camera and captions in sync.

**Stage: foundations.** There is no usable editor yet. The architecture is decided: C++20, Qt Quick, direct FFmpeg and D3D11 on Windows, with a CPU route. An interactive prototype plays a fixed synthetic multicamera sequence and supports seeking, a linked roll, picture-in-picture and a color lookup table.

The headless editing core is being built in `core/`. It covers exact time, linked edits with undo, immutable render plans and [crash-safe project files](docs/PROJECT_FORMAT.md). [Build and test it](CONTRIBUTING.md#build-and-test-on-windows) with `./scripts/build.ps1`. A first desktop window imports media, shows the exact picture at the playhead and edits the timeline. It does not play yet.

The [phase 1 results](docs/PHASE_1_RESULTS.md) summarize what was measured. The [decision records](docs/adr/README.md) explain what was chosen and what would change it.

Start with the [GPU and reverse playback guide](experiments/integrated/GPU_TRIALS.md) and [device-clock results](docs/GPU_REVERSE_SYNC.md). Double-click **LibreStory GPU.cmd** in the integrated trial directory after building to select a three-layer preview on Intel, NVIDIA or CPU proxies.

The [first integrated trial](experiments/integrated/README.md), [initial 4K measurements](docs/INTEGRATED_TRIALS.md) and [earlier comparisons](docs/TRIALS.md) cover the prerequisites and alternative designs.

## Try the timing experiment

Python 3.10 or later is sufficient. No packages, media, network access or GPU are required.

```sh
python -B experiments/timebase.py
```

The five checks cover fractional frame rates, adjacent cuts, variable frame durations, tie rounding and invalid coordinates. At 30000/1001 fps and 48 kHz, rounding every frame to 1,602 samples adds 4,000 samples across 10,000 frames. Mapping absolute boundaries gives exactly 16,016,000 samples. The native timing trial also verifies a decoded one-hour file.

## Design direction

- Share a headless edit plan between the monitor and export.
- Keep source media immutable and make linked edits reversible.
- Support offline editing, optional acceleration and an explicit software fallback.
- Evaluate Windows first while keeping media and timeline interfaces portable.

## Project guide

| Question | Start here |
|---|---|
| What is being built first? | [Roadmap and open decisions](ROADMAP.md) |
| How will the editor work? | [Architecture](docs/ARCHITECTURE_PROPOSAL.md) · [Decisions](docs/adr/README.md) · [Technology review](docs/TECHNOLOGY_BENCHMARK.md) · [Phase 1 results](docs/PHASE_1_RESULTS.md) |
| How will editing behavior and files be preserved? | [Migration plan](docs/MIGRATION_PLAN.md) · [Risk register](docs/RISK_REGISTER.md) |
| How will we judge a prototype? | [Testing strategy](docs/TESTING_STRATEGY.md) · [Performance targets](docs/PERFORMANCE_STRATEGY.md) |
| What can we redistribute? | [License and provenance](docs/LICENSE_ANALYSIS.md) |

See [how to contribute](CONTRIBUTING.md), the [security policy](SECURITY.md) and the [changelog](CHANGELOG.md). Keep private recordings and personal data out of reports.

## License

LibreStory is licensed under the [GNU General Public License, version 3 only](LICENSE) (GPL-3.0-only). Contributions must be compatible with that license.
