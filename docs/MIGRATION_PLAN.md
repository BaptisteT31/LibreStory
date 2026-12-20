# LibreStory | Migration plan

**Scope** — preserve editing behavior and user data while building a separate implementation. The original editor remains an independent reference. No direct import of its Git history, footage or binaries is required.

## Component disposition

“Keep” preserves semantics and acceptance criteria. “Adapt” requires an explicit mapping. “Rewrite” indicates new implementation. “Replace” delegates to a maintained dependency behind tests. “New” fills a gap. Source reuse always requires provenance review.

| Existing area | Decision | Target and migration test |
|---|---|---|
| Launcher, batch installer and bundled executable | Replace | Signed installer and optional portable package. Clean Windows VM launches without a shell or preinstalled codecs. |
| models.py project, tracks, markers | Adapt | Stable UUIDs, ordered tracks, explicit roles and references. Load v0 and v1 copies and compare visible order, groups and ranges. |
| models.py split, speed and reverse | Keep rules, rewrite math | Exact source intervals. Check first/last frame and split-then-join with fractional speeds in both directions. |
| commands.py snapshots | Rewrite | Invertible edit transactions with periodic checkpoints and byte budget. Undo 100 linked edits, verify semantic identity. |
| main.py project IO and autosave | Rewrite | Staged versioned import and per-project recovery. Cancel, disk-full and future-version tests must preserve the last good revision. |
| main.py AV grouping, ripple, facecam | Keep behavior | Apply changes to the complete linked set in one transaction. Each side of a split has a distinct group. Delete one half and undo. |
| main.py silence removal and SRT | Adapt | Nondestructive silence suggestions and timed caption track. Preserve cue text, line breaks, offsets and manual edits. |
| main.py docks, monitor and inspector | Rewrite | Accessible shell backed by commands. Verify keyboard editing, inspector changes and source/program independence. |
| timeline_view.py drawing and hit handling | Rewrite | Visible-range queries, pooled items, exact coordinate transforms and independent hit tests across DPI and zoom. |
| effects.py schemas | Adapt | Versioned typed parameters with valid ranges, bypass status and migration reports. Preserve unsupported data. |
| ffmpeg_render.py graph strings | Replace | Compare libav, MLT and GES plans. Require reference pixels and PCM across preview/export, gaps and long cut lists. |
| ffmpeg_render.py presets and encoder probes | Adapt | Validate codec, container, chroma, alpha, bitrate and device per profile. Retry on CPU only with visible policy. |
| playback.py direct player | Replace | Shared scheduler, audio clock, presentation surfaces and seek generation. Compare mute, solo, fades, speed and pan on all routes. |
| media_cache.py | Rewrite | Indexed cache, bounded reverse windows, leases, atomic publish and low-priority proxies. Reject partial artifacts and retain active entries. |
| vu_meter.py | Adapt | Post-mix peak/RMS, calibrated meters and later LUFS. Verify known stereo tones and channel routing. |
| tests/test_core.py | Keep intent | Rebuild independent fixtures and golden oracles. Classify expected differences instead of preserving incorrect behavior. |
| Logos, recordings, caches, local settings | Exclude | Commission original identity and generate redistributable fixtures. Never require developer-local data. |
| HDR, plugins, nested sequences, multicam, extensible automation, local AI | New | Separate feature gates after the core workflow passes. |

## Read-only legacy import contract

1. Read a copy under size, depth and item-count limits. Accept a plain project or a recognized autosave envelope. Treat absent version as v0. Validate types before defaults. Reject unknown future schemas for editing and preserve bytes. Decline arbitrary JSON.
2. Resolve legacy track indexes through an explicit ID table. Detect missing tracks, duplicate clip IDs, invalid categories, nonfinite values, invalid rates, impossible durations and dangling links. Show proposed repairs. Never infer a different edit silently.
3. Convert decimal seconds through decimal strings to rational time. Do not silently interpret 29.97 as 30000/1001. Offer a source-metadata reconciliation report. Store original values and the chosen rounding policy. Preserve markers and In/Out endpoints.
4. Normalize paths relative to the imported file where supported. Require consent before external access. Missing media retains identity and dimensions when known. Match relinks by stream properties and fingerprint, with explicit review of ambiguous matches.
5. Preserve source crop fractions, project-pixel positions, fit/fill, borders, titles and audio mix roles. Keep legacy source-pixel effect crops distinct. Map crossfade policy and linked groups before enabling edits. Mark unknown effects unavailable and retain the payload.
6. Compare the staged model to an expected manifest. Save into a new destination, reopen and compare semantic equality. Keep input bytes unchanged. No promise of reverse compatibility with the older application.

## Cutover and rollback

| Increment | Exit evidence | Rollback |
|---|---|---|
| Inventory | Canonical fixture list, source provenance and known deviations | Keep legacy files untouched. |
| Reader | Every required field mapped, warning or refusal for every unsupported field | Discard staged import. |
| Edit core | Stable command replay, links and inverse operations | Reopen last validated snapshot. |
| Playback/export | Pixel, sample, timing and long-command tests pass | Select verified software path or keep export unavailable. |
| Desktop | Complete screen-recording scenario with keyboard and mouse | Return to independent legacy project copy. |
| Distribution | Clean install, update, uninstall, rollback, source archive and license checks | Retain previous signed release and compatible project reader. |

Track deviations as issues with fixture ID, expected result, observed result, owner and disposition. Require approval before changing default behavior. [Testing strategy](TESTING_STRATEGY.md) defines the comparison methods.
