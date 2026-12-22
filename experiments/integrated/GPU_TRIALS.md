# D3D11, reverse playback and real-time audio

Follow the [integrated trial setup](README.md) to create the two originals and proxies, install the pinned libraries and build the programs. The GPU path also requires D3DCompiler 47, Direct3D feature level 11 and D3D11VA decode of both sources. These scripts use the existing ignored build tree. Run commands from the repository root in PowerShell.

## Try the three-layer monitor

Double-click **LibreStory GPU.cmd**. Select NVIDIA or Intel for native textures, or choose CPU proxies. The original **LibreStory.cmd** still opens the two-layer CPU trial. The trial is a fixed synthetic edit. Pause before seeking to frame 180 to inspect the reversed clip marked REV. The V3 button hides or restores that layer. The two gaps should show no residual inset. Space starts or stops playback. A failed GPU initialization is reported explicitly.

```powershell
$trial = './experiments/integrated/run.ps1'
& $trial -Target studio -Options nvidia
& $trial -Target studio -Options intel-half
& $trial -Target studio -Options three-proxy
```

The supported GPU modes are `intel`, `nvidia`, `intel-half` and `nvidia-half`. The two CPU three-layer quality variants on the originals are `three-full` and `three-half`. The Qt trial chooses the first hardware adapter of the named vendor by LUID and checks the actual device. The separate GPU console program uses FFmpeg adapter numbers. **Verify the vendor IDs in its output** because the order can differ between processes. The following commands and report assume console 0 is Intel and 1 is NVIDIA.

## Real-time sample clock

Generate the raw program first. The same generator and raw samples feed both the earlier offline MOV verifier and this real-time device test. The pilot takes six seconds. The full command plays exactly 108,000 frames at 30000/1001 fps, about 60 minutes and four seconds. Leave the small marker window open, the computer awake and the same output selected. Minimization, locking the session and other GPU load can affect the measurements.

```powershell
& $trial -Target sync
& $trial -Target live -Options 180
python -B experiments/integrated/live_report.py --short
& $trial -Target live
python -B experiments/integrated/live_report.py
```

A second console can read checkpoints with `python -B experiments/integrated/live_report.py --progress`. Only a run with a completion record counts. The five one-second audio blocks carry actual PCM with isolated one-LSB pulses on both channels. The test makes no volume changes and captures no microphone or desktop audio. The live video is the raw flash stream in a Qt Quick item. It does not decode 4K footage. The test is independent of the simultaneous 4K workload.

The second argument selects thread scheduling. `normal` is the default and `mmcss` registers the interface and render threads for multimedia playback. The third argument is the clock poll interval, 1 to 4 ms. `live_report.py --check` returns 1 when a strict limit fails and 2 when the log is unusable.

## Archived and traced runs

Prefer `evidence.py` for new measurements. It stores each run in its own directory instead of overwriting logs. The sixth studio argument selects the decoder policy: `restart` is the historical baseline, `bounded` limits recovery, `skip` (default) also drops non-reference pictures before a target, and `standby` prepares known jumps on a second decoder per layer at a cost of about 1.5 GiB.

```powershell
python -B experiments/integrated/evidence.py RUN_ID studio intel-half 60 16 8 warm standby
python -B experiments/integrated/trace_report.py build/evidence/REVISION/RUN_ID
```

The [phase 1 results](../../docs/PHASE_1_RESULTS.md) list the other targets: `seekproof`, `tileproof`, `engines` and `timeline`.

## CPU and GPU correctness

```powershell
foreach ($mode in 'proxy','half','full') {
    & $trial -Target reverse -Options $mode
}
& $trial -Target stress -Options half,cache
foreach ($adapter in 0,1) {
    foreach ($job in 'seek','validate','checkwarm','checktiles','stress','reverse','warm','tiles') {
        & $trial -Target gpu -Options $adapter,full,$job
    }
}
```

The CPU reverse test compares all 15 image hashes in direct, cached, cached and direct order. The three-layer CPU test compares the cached results to fresh uncached decoders. The GPU seek test checks both streams around GOP boundaries. Validation reads back twelve complete RGBA textures and compares every channel with a separate software decoder and a double-precision reference. Any channel error above two codes fails, as does a nonopaque alpha. Validation includes gaps, changing camera, a dissolve, reverse, disabling layers and bypassing the LUT.

The timed GPU program waits for completion of every output using a D3D11 event. It does not map pixels to the CPU. The `stress` run builds the reverse window on demand. The `warm` run prepares it before timing. The `tiles` variant prepares all distinct third-angle images, capped at 448 MiB of reduced texture payload. Its one-time cost is logged separately. All three are local synthetic experiments. Do not equate time to submit work with GPU completion time.

## Real-time presentation

Automatic playback is silent and uses the output sample clock. Each invocation opens a visible window, scrubs through obsolete requests, verifies the final cursor and reset, then times the specified sequence. The last three arguments select the lookahead bound, audio preroll and third-layer preparation policy. The default lookahead is 16 frames, audio preroll is zero and the default GPU policy is `warm`.

```powershell
foreach ($policy in 'cold','warm','tiles') {
    foreach ($mode in 'nvidia','intel') {
        & $trial -Target studio -Options $mode,24,16,0,$policy
    }
}
foreach ($mode in 'nvidia','intel') {
    & $trial -Target studio -Options $mode,600,16,0,warm
}
python -B experiments/integrated/gpu_report.py --tiles --soak 600
& $trial -Target studio -Options intel,600,16,0,tiles
python -B experiments/integrated/gpu_report.py --tiles --soak 600 --intel-tiles
```

For memory counters, start `./experiments/integrated/gpu_memory.ps1` in another console just before the two ten-minute runs, with no other copy of the trial open. Append `--memory` to the report command after both complete. The readings are sampled Windows process counters across adapters. They exclude system-wide measurements and are not an allocator trace.

The extra Intel run measures the full tile cache. Run the sampler with `-Tiles -Seconds 500` during that run to keep its memory readings in a separate file. Optional local chart generation uses Matplotlib after the long runs. Run `python -B experiments/integrated/chart.py` and open `build/integrated/playback.png`. Logs with the same configuration names are overwritten on rerun. Check each test's exit status before interpreting the logs. See the [experiment report](../../docs/GPU_REVERSE_SYNC.md).
