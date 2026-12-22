# ADR 004 | D3D11 on Windows with a CPU route

**Status:** Accepted · **Date:** 22 December 2026 · **Decided by:** project owner (BaptisteT31)

## Context

4K HEVC with several layers needs hardware decoding. Drivers can fail, and some machines have no suitable GPU.

## Decision

Decode with D3D11VA and compose with D3D11 compute shaders on the adapter that Qt uses. Keep a CPU evaluator as the reference and a proxy route for machines or sessions without a usable GPU.

Standby decoders, which prepare the next known jump, stay **experimental** until their memory cost is reduced.

## Evidence

Over ten minutes, 0.06 to 0.18 % of frames were missing on Intel and NVIDIA, at half size and full UHD. The target is 0.5 %. The largest pixel error against the software reference was one 8-bit code. See the [phase 1 results](../PHASE_1_RESULTS.md).

## Consequences

- Standby decoders cost about 1.5 GiB. Total private memory reached 3.6 to 4.2 GiB for a 4 GiB target.
- Cached pictures are keyed by source, frame, crop, size, color and device generation. The byte bound includes leased textures.
- Device loss was simulated. A loss forced by the driver, and AMD graphics, are untested.

## Revisit when

Memory cannot be reduced, AMD fails, a real driver loss does not recover, or another API passes with less effort.
