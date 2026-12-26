# LibreStory

LibreStory is an open-source desktop video editor for Windows. Its first goal is to cut a screen recording while the microphone, face camera and captions stay in sync.

**Stage: early development.** The desktop editor imports, cuts, plays and exports. There is no release or installer yet, so you have to [build it](CONTRIBUTING.md#build-and-test-on-windows). The [user guide](docs/USER_GUIDE.md) then shows a first edit. It has been tested on one Windows 11 computer, mostly with generated media. Keep copies of projects that matter to you.

## What works today

| Area | Features |
|---|---|
| Timeline | Several picture and sound tracks, linked clips, several clips at once, split, trim, move with snapping, ripple delete, markers, undo, all of it also by keyboard |
| Pictures | Position, scale, crop, rotation, mirror, round corners, borders, opacity, movement over time, crossfades, wipes and pushes, fades, blurred or black areas, texts, subtitles from speech, SRT subtitles in and out, speed from 10 to 1000 percent, also changing evenly, backwards |
| Sound | Choice of the sound device, volume, balance, low cut, even level, room, hall and echo, music that goes down under a voice, fades, waveforms, level meter, mute and solo, loudness for online video, finding and cutting silences |
| Files | H.264, HEVC and other common formats, variable frame rates, search for missing media, [crash-safe projects](docs/PROJECT_FORMAT.md) |
| Export | H.264 and AAC in MP4, lossless FFV1 and FLAC in MKV, or the sound alone in WAV, whole or between two marks |

Media files are decoded in a separate process that runs in a sandbox. Decoding, color conversion and H.264 encoding use the GPU if possible, and the CPU otherwise.

**Not there yet:** more sound effects and HDR. The [roadmap](ROADMAP.md) has the order, and the [changelog](CHANGELOG.md) has the details.

## How it is built

C++20, Qt Quick, FFmpeg libraries and D3D11. The editing core in `core/` uses only the C++ standard library. The preview and the export draw from the same plan. The [decision records](docs/adr/README.md) explain what was chosen and what would change it.

- Source media is never changed. The last 1,000 edits on the timeline can be undone.
- Everything works offline.
- Windows comes first. Media and timeline interfaces stay portable.

## Experiments

These came before the editor and led to its design: the [phase 1 results](docs/PHASE_1_RESULTS.md), the [GPU and reverse playback guide](experiments/integrated/GPU_TRIALS.md), the [device-clock results](docs/GPU_REVERSE_SYNC.md), the [first integrated trial](experiments/integrated/README.md), the [4K measurements](docs/INTEGRATED_TRIALS.md) and [earlier comparisons](docs/TRIALS.md).

The timing experiment only needs Python 3.10 or later:

```sh
python -B experiments/timebase.py
```

The five checks cover fractional frame rates, adjacent cuts, variable frame durations, tie rounding and invalid coordinates. At 30000/1001 fps and 48 kHz, rounding every frame to 1,602 samples adds 4,000 samples across 10,000 frames. Mapping absolute boundaries gives exactly 16,016,000 samples. The native timing trial also verifies a decoded one-hour file.

## Project guide

| Question | Start here |
|---|---|
| How do I make a first edit? | [User guide](docs/USER_GUIDE.md) |
| What comes next? | [Roadmap and open decisions](ROADMAP.md) |
| How does the editor work? | [Architecture](docs/ARCHITECTURE_PROPOSAL.md) · [Decisions](docs/adr/README.md) · [Technology review](docs/TECHNOLOGY_BENCHMARK.md) · [Phase 1 results](docs/PHASE_1_RESULTS.md) |
| How will editing behavior and files be preserved? | [Migration plan](docs/MIGRATION_PLAN.md) · [Risk register](docs/RISK_REGISTER.md) |
| How is it tested and measured? | [Testing strategy](docs/TESTING_STRATEGY.md) · [Performance targets](docs/PERFORMANCE_STRATEGY.md) |
| What can we redistribute? | [License and provenance](docs/LICENSE_ANALYSIS.md) |

## Contribute

Contributions are welcome, with or without code: tests on other computers, bug reports, documentation, ideas and fixes. [How to contribute](CONTRIBUTING.md) explains where to start, and the [authors](AUTHORS) file credits everyone who helped. The project has a [code of conduct](CODE_OF_CONDUCT.md), a [security policy](SECURITY.md) and a [changelog](CHANGELOG.md).

Keep private recordings and personal data out of reports.

## License

LibreStory is licensed under the [GNU General Public License, version 3 only](LICENSE) (GPL-3.0-only). Contributions must be compatible with that license.
