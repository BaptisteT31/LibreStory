# LibreStory | Project format

**Schema 2 · Not stable yet.** Schema 1 projects still open, and become schema 2 when saved. There is no release, so a later change may come without a migration. It implements [ADR 005](adr/005-project-storage.md).

A project is one folder. Everything in it is UTF-8 text.

| File | Contents |
|---|---|
| `project.json` | The current generation: one complete revision |
| `project.prev.json` | The generation before it |
| `journal-N.log` | Every edit made after revision N |
| `project.lock` | Exists only while an editor has the project open |

## Manifest

One JSON object with `schema`, `revision`, `nextId`, `rate`, `sampleRate`, `assets`, `tracks` and `checksum`. Numbers are integers. Exact times and rates are `[numerator, denominator]`. A clip stores its frame range in the sequence, the lowest source time it uses in seconds, its speed and its direction.

An asset is one stream of one media file: its extent in seconds, `file` and `stream`, the position in that file. `file` uses forward slashes. It is relative to the project folder if the file is inside it, so the folder can move as a whole, and absolute otherwise. It is empty for a clip without media. Schema 1 had neither field.

The editor does not open media from a network path in a project, because opening someone else's project must not contact a server.

The checksum is CRC-64/XZ over every byte before `,\n"checksum"`. It is verified before the content is parsed. It detects accidental damage and does not protect against forgery.

## Journal

One record per line: a decimal checksum, a space and a JSON object with `revision`, `nextId` and `changes`. Each change is `[track, before, after]`, where a missing side is `null`. The checksum continues from the previous record, so records cannot be removed, repeated or reordered unnoticed.

Applying a record requires the exact `before` value and passes the same checks as a new edit. A new generation is written when a journal reaches 16 MiB.

## Saving

1. Write the new manifest to `project.tmp` and flush it.
2. Rename `project.json` to `project.prev.json`.
3. Rename `project.tmp` to `project.json`.
4. If the saved change is not in a journal, write the same generation again as `project.prev.json`. Damage to one file then never loses it.
5. Delete journals older than both generations.

If a write fails, the session keeps the edit and the next save writes a complete generation.

## Opening

| Found | Result |
|---|---|
| Intact manifest and journal | The last stored revision |
| Incomplete last line | That write never finished. It is discarded and reported |
| `project.json` missing | A save was interrupted. The previous generation and its journal give the last completed save |
| `project.json` damaged | Same recovery, but the folder becomes read-only for the editor. The recovered edit can be saved elsewhere |
| Damaged record | Edits up to that record are recovered and reported. The folder becomes read-only for the editor |
| Newer schema | Refused, and nothing is written. The older generation is not opened in its place |
| Both generations damaged | Refused, and nothing is written |

## Limits

- A journal cut exactly after a complete record opens at that earlier revision without a warning. Nothing distinguishes it from a stop before the next write.
- Undo history is not stored.
- A media file that was moved or replaced is not found again or detected.
- Tests stop the process at each step and simulate a full disk. Real power loss, network folders and synchronized folders are untested.
