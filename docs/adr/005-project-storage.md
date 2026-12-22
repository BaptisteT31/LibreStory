# ADR 005 | Portable manifest and checksummed journal

**Status:** Accepted · **Date:** 22 December 2026 · **Decided by:** project owner (BaptisteT31)

## Context

A crash, a full disk or a damaged file must never silently change or lose an edit. Project files should stay readable without the editor.

## Decision

Save a versioned UTF-8 manifest and keep the previous valid generation. Record each change in a separate append-only journal with checksums. Refuse unknown future versions and never overwrite them. SQLite may hold indexes that can be rebuilt, not the project itself.

## Evidence

The journal survived 36 interrupted write boundaries, 32 disk-full failures, truncation at every byte and 12 process kills. None of the byte flips loaded silently wrong. SQLite loaded 23 of 150 byte flips with a silently wrong edit in its default configuration. See the [phase 1 results](../PHASE_1_RESULTS.md).

## Consequences

- Reopening 10,000 clips takes 57 ms, against 20 ms with SQLite. Both are fast enough.
- The format, its migrations and its recovery rules are ours to maintain.
- Power loss, network folders and synchronized folders are untested.

## Revisit when

Power-loss, migration or large-project tests favor a transactional container.
