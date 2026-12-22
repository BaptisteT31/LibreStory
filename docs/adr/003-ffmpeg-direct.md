# ADR 003 | FFmpeg libraries called directly

**Status:** Accepted · **Date:** 22 December 2026 · **Decided by:** project owner (BaptisteT31)

## Context

The media engine must return the exact requested picture, stop quickly when a request is obsolete, and stay within a known memory budget.

## Decision

Call the FFmpeg libraries through a narrow, versioned adapter. Keep MLT outside the product as an independent engine for comparison tests. Do not use GStreamer Editing Services for now.

## Evidence

| | FFmpeg direct | MLT 7.42 |
|---|---:|---:|
| Wrong pictures or samples | 0 | 0 |
| Sequential speed | 3,530 fps | 298 fps |
| Random frame p95 | 9.0 ms | 24.2 ms |
| Private memory | 81 MiB | 358 MiB |

One 1280×720 H.264 plan on one laptop. The tested GES path produced extra output. See the [phase 1 results](../PHASE_1_RESULTS.md).

## Consequences

- Transitions, audio mixing and effects are our own code and need their own references.
- The decoder must drain stale output after every flush, verify each returned timestamp and bound attempts, pictures and time per request.
- Distribution needs a reduced FFmpeg build with recorded flags and source.

## Revisit when

Effects or audio work needs a framework, and that framework passes the same fixtures, cancellation and installation tests with less custom code.
