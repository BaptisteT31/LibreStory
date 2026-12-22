# ADR 002 | C++20 and Qt Quick

**Status:** Accepted · **Date:** 22 December 2026 · **Decided by:** project owner (BaptisteT31)

## Context

The editor needs native video surfaces, a timeline that stays responsive with thousands of clips, and a toolchain a small team can maintain. C++ and Rust edit kernels passed the same tests earlier.

## Decision

Use C++20 for the core, the media engine and the desktop shell, and Qt Quick for the interface. Use one compiler and one C runtime for everything that ships.

The timeline is a custom scene graph item. Per-frame work stays out of QML bindings.

## Evidence

With 10,000 clips, 95 % of actions reached the swap within 33 ms during two UHD decodes and across displays with different scales. See the [phase 1 results](../PHASE_1_RESULTS.md).

## Consequences

- Lifetime and thread ownership need explicit review, warnings as errors and sanitizers where the toolchain has them.
- Known gaps: continuous window resize (p95 123 ms) and display scales of 188 % and 250 % (p95 35 and 37 ms) miss the 33 ms budget.
- Keyboard, input methods and screen readers are not tested yet.

## Revisit when

Resize or high scale cannot be brought within budget, or another stack proves safer at an acceptable binding and packaging cost.
