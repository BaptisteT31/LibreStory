# ADR 001 | Pure edit model and immutable render plans

**Status:** Accepted · **Date:** 22 December 2026 · **Decided by:** project owner (BaptisteT31)

## Context

A direct player and a separate renderer can disagree about the same edit. Linked audio, video and overlays must change together, and undo must restore them exactly.

## Decision

The core owns sequences, tracks, clips and links as plain values. Every change is a command against a known revision. It is validated completely before it is applied, or it is rejected without any change. A plan compiler turns one revision into an immutable render plan. The monitor and the export evaluate that same plan.

The core has no dependency on Qt, FFmpeg or a GPU.

## Evidence

One plan gave exact pictures and samples in two independent engines. 100 linked edits and 100 undos restored the exact state in every timeline run. See the [phase 1 results](../PHASE_1_RESULTS.md).

## Consequences

- One contract covers preview, range export and full export.
- A plan compiler has to be written and tested.
- Time is rational or integral everywhere. Floating point is for display only.

## Revisit when

A maintained framework represents every reference edit without a lossy round trip.
