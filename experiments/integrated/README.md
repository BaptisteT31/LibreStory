# LibreStory integrated trial

This Windows experiment plays a fixed, synthetic multicamera sequence. It does not open user media, save projects or export edits. The trial runs locally. No network access is needed once the dependencies are present.

For the newer three-layer monitor, native GPU textures, reverse playback and hour-long device test, follow the [GPU trial guide](GPU_TRIALS.md) after building.

## Build and interact

Use the Qt, compiler, Python, NumPy, PyAV and pinned MSYS2 FFmpeg prerequisites in the [Windows setup](../README.md). The fixture generator uses a separate FFmpeg CLI with H.264 and HEVC NVENC encoders, plus ffprobe and an NVIDIA adapter. The actual monitor decodes with the native FFmpeg libraries and needs a 48 kHz stereo output device. Run these commands from the repository root in PowerShell.

```powershell
python -B experiments/integrated/fixtures.py
./experiments/integrated/build.ps1
./experiments/integrated/run.ps1
```

With the default Qt paths, double-click **LibreStory.cmd** in this directory after building. Open the window with `-Options proxy` or `-Options full` to select another quality. The default is half resolution. Space toggles playback. The arrow keys step by one frame. Drag on any track to seek. The roll buttons shift the first cut on the two cameras and the mix, up to 18 frames either way. Reset cut restores the original boundary. Inset and LUT toggle real rendering work. The monitor renders the current frame on a worker, with one pending request and a generation check before publication. A decoder call already in progress may still finish.

Playback starts paused. Interactive audio consists of synthesized tones, and Mute substitutes zeros in the application's PCM buffer. Automatic tests send silence to the selected Windows device and never change endpoint volume. The timeline displays the programmed amplitude envelope. The graphics path is an SDR CPU composite with an 8-bit per-channel lookup table, uploaded via QQuickPaintedItem. Even at full resolution this monitor cannot validate 10-bit grading.

## Reproduce the measurements

Keep the output device connected. Run one timed program at a time and keep the Qt window visible. A positive duration selects automatic silent playback. Script arguments after `-Options` are comma-separated in PowerShell. Generated media, logs and screenshots go under `build/integrated`. Reruns overwrite the corresponding outputs. The generator reuses existing clips and checks their structure. Use a separate clean checkout to test a different generator.

```powershell
$trial = './experiments/integrated/run.ps1'
& $trial -Target sync
python -B experiments/integrated/verify_sync.py
& $trial -Target playback -Options half,600,long-half,1
& $trial -Target playback -Options half,600,buffer-half,16
& $trial -Target studio -Options half,24,0
foreach ($mode in 'half','full','proxy') {
    & $trial -Target studio -Options $mode,24,16
    & $trial -Target stress -Options $mode
}
& $trial -Target transfer -Options 0
& $trial -Target transfer -Options 1
& $trial -Target studio -Options half,24,16,4
& $trial -Target studio -Options full,24,16,4
& $trial -Target studio -Options full,5,15,0
& $trial -Target studio -Options half,5,15,0
python -B experiments/integrated/report.py
```

- **sync** writes 16×16 grayscale flashes and mono impulses using absolute sample boundaries. The verification script muxes a lossless MOV with FFmpeg, then uses PyAV to decode the entire result and compare it with a rational-time oracle.
- **playback** checks a linked roll, reverse seek and image hashes, then counts completed images against [Windows device sample positions](https://learn.microsoft.com/en-us/windows/win32/api/mmeapi/nf-mmeapi-waveoutgetposition). The last parameter limits how many future frames the engine may render. It exits when the last frame has been computed. Zero seconds runs one unpaced cycle.
- **studio** injects a roll, 80 rapid seeks and a reset before starting its clock. A depth of zero requests frames on demand. A positive depth queues decoded images and schedules them 8 ms before the sample boundary. The optional fourth argument preloads that many future frames before writing audio. Timed runs default to zero preroll. The log records the first [Qt frameSwapped signal](https://doc.qt.io/qt-6/qquickwindow.html#frameSwapped) per image ID. A screenshot is taken after timing ends.
- **stress** adds a third video layer with independent edits, motion, two gaps and a reverse segment. Timing excludes hashing and the separate replay check. Replay uses new decoder state and compares full image hashes at 25 positions.
- **transfer** requires the indicated DXGI adapter to support D3D11VA decode of both clips. Check the printed vendor ID. The test stops on software fallback, incomplete results or a pixel mismatch. The report assumes two adapters. Never interpret a missing run as a zero-cost transfer.

A build failure or nonzero program exit invalidates that run even if an old log exists. The local program depends on the development runtime. It is not a distributable package. See the [experiment report](../../docs/INTEGRATED_TRIALS.md) for limitations and the decision.
