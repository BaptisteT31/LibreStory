# LibreStory

LibreStory is an open-source, Windows-first project to build a desktop non-linear video editor. Its first editing workflow will be cutting a screen recording while keeping the microphone, face camera and captions in sync.

**Stage: architecture research.** This repository contains design proposals and a runnable timing experiment. There is no editor build or installer yet. The desktop toolkit, media backend and GPU path are under evaluation.

## Try the timing experiment

Python 3.10 or later is sufficient. No packages, media, network access or GPU are required.

```sh
python -B experiments/timebase.py
```

The five checks cover fractional frame rates, adjacent cuts, variable frame durations, tie rounding and invalid coordinates. At 30000/1001 fps and 48 kHz, rounding every frame to 1,602 samples adds 4,000 samples across 10,000 frames. Mapping absolute boundaries gives exactly 16,016,000 samples. This is a reference for a future native implementation.

## Design direction

- Share a headless edit plan between the monitor and export.
- Keep source media immutable and make linked edits reversible.
- Support offline editing, optional acceleration and an explicit software fallback.
- Evaluate Windows first while keeping media and timeline interfaces portable.

Read the [architecture proposal](docs/ARCHITECTURE_PROPOSAL.md) and [migration plan](docs/MIGRATION_PLAN.md). All editor capabilities described there are proposals. Early contributions are most useful as small, independently verifiable test cases with synthetic input.

## License

LibreStory is licensed under the [GNU General Public License, version 3 only](LICENSE) (GPL-3.0-only). Contributions must be compatible with that license.
