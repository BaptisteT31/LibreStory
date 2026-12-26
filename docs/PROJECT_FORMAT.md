# LibreStory | Project format

**Schema 31 · Not stable yet.** Schema 1 to 30 projects still open. The first edit or save writes them as schema 31. There is no release, so a later change may come without a migration. It implements [ADR 005](adr/005-project-storage.md).

A project is one folder. Everything in it is UTF-8 text.

| File | Contents |
|---|---|
| `project.json` | The current generation: one complete revision |
| `project.prev.json` | The generation before it |
| `journal-N.log` | Every edit made after revision N |
| `project.lock` | Exists only while an editor has the project open |

## Manifest

One JSON object with `schema`, `revision`, `nextId`, `rate`, `sampleRate`, `canvas`, `assets`, `tracks` and `checksum`. Numbers are integers. Exact times and rates are `[numerator, denominator]`. A clip stores its frame range in the sequence, the lowest source time it uses in seconds, its speed and its direction. `ramp` is what each frame adds to `speed`, which then is the speed at the start. It can be below zero, but the speed after the last frame is not. Without it, the speed stays. Schema 1 to 26 did not have it.

`canvas` is the picture size of the sequence in pixels, `[width, height]`. Both are even. Schema 1 and 2 had none and use 1920 by 1080.

A track has `locked`, `muted` and `solo`. A muted track is not heard or seen. As soon as one track has `solo`, neither are the tracks of the same kind without it. Schema 1 to 5 had only `locked`.

A picture clip that does not simply fill the canvas also has a `placement`. All its values are fractions:

| Field | Meaning |
|---|---|
| `x`, `y` | Centre of the picture, measured from the centre of the canvas in canvas widths and heights. Positive is right and down |
| `scale` | 1 fits the whole picture on the canvas |
| `left`, `top`, `right`, `bottom` | Hidden part on each side, as a share of the picture. The rest stays in place |
| `opacity` | From 0 to 1 |
| `turn` | Clockwise around the centre of the whole picture, in degrees from -3600 to 3600. Left out if it is 0. Schema 1 to 28 did not have it |

A clip with another volume or balance, with fades or with a sound effect, has `levels`, which schema 1 to 3 did not have:

| Field | Meaning |
|---|---|
| `volume` | Factor from 0 to 10, 1 for a picture |
| `fadeIn`, `fadeOut` | Length in frames at the start and at the end of the clip. Together they fit into it |
| `crossfade` | Length in frames at the start, during which the clip before it goes on and gives way. Schema 4 did not have it. Not together with `fadeIn` |
| `balance` | From -1, the left side only, to 1, the right side only. 0 for a picture. Schema 1 to 9 did not have it |
| `lowCut` | What lies below this frequency of the file is removed, from 10 to 500 Hz, or 0. 0 for a picture. Schema 1 to 11 did not have it |
| `even`, `usual` | How far quiet and loud parts are brought to the usual loudness, from 0 to 1, and that loudness in LUFS, from -70 to 0. Both are 0 without this effect and for a picture. Schema 1 to 12 did not have them |
| `under` | How many decibels lower the clip plays while a sound without this is heard, from 0 to 40. 0 for a picture. Schema 1 to 14 did not have it |
| `keepPitch` | Whether a `speed` other than 1 keeps the pitch. `false` for a picture. Schema 1 to 16 did not have it, and their sounds change their pitch |
| `denoise` | By how many decibels a steady noise gets lower, from 0 to 40. 0 for a picture. Schema 1 to 19 did not have it |
| `tone` | Optional. `bass`, `clarity` and `treble`, each from -12 to 12 decibels. [equalizer.hpp](../engine/audio/equalizer.hpp) defines what they do. Schema 1 to 20 did not have it |
| `space` | Optional. `room` is `small`, `hall` or `echo`, and `amount` from 1 to 100 says how much comes back from there. [reverb.hpp](../engine/audio/reverb.hpp) defines it. Schema 1 to 30 did not have it |
| `line` | Optional. Points with a time `at` in the file and a `volume` from 0 to 10, which multiplies that of the clip. It changes evenly between two points and stands still outside them. Schema 1 to 17 did not have it |

A crossfade is shorter, or a plain cut, if the clip before it does not end there, has a fade out or has too little left in its file.

A sound fades in proportion to time. A picture fades through its opacity.

A picture clip that shows words instead of a file has a `text`, which schema 1 to 6 did not have:

| Field | Meaning |
|---|---|
| `content` | The words, up to 10,000 bytes. Never empty |
| `size` | Of the letters, as a share of the canvas height |
| `color` | Red, green and blue as one integer, `red * 65536 + green * 256 + blue` |
| `box` | Whether there is a dark area behind the words |
| `font` | Name of the font family, up to 200 bytes. Empty means Segoe UI. A computer without this font shows another one |
| `bold` | Whether the letters are bold |
| `outline` | How far the outline goes around the letters, as a share of `size`, from 0 to 1/2 |
| `outlineColor` | Like `color` |

Schema 7 to 23 did not have the last four. They are then empty, `false`, 0 and 0. The lines break inside a margin of 5 percent on each side.

A picture clip that hides what lies below it has a `cover`, which schema 1 to 8 did not have. It has no `text`, and its `placement` keeps a `scale` of 1 and no crop:

| Field | Meaning |
|---|---|
| `width`, `height` | Of the rectangle, as a share of the canvas. More than 0 and up to 2 |
| `blur` | How far colors spread, as a share of the canvas height, up to one half. 0 is plain black |

A picture clip that moves over time has a `path`, which schema 1 to 10 did not have. It is a list of up to 10,000 points in rising order:

| Field | Meaning |
|---|---|
| `at` | Moment of the source in seconds, inside the asset. A trimmed clip keeps the points of the part that is cut off |
| `placement` | As above |
| `width`, `height` | Only for a `cover` |

Between two points every value changes evenly. With `"smooth":true` beside the `path`, which schema 1 to 13 did not have, it starts and stops gently instead: a share *t* of the time becomes *t*²(3 − 2*t*) of the way. Before the first and after the last it stands still. The `placement` and the size of the `cover` of the clip are those of the first point.

A picture clip from a file with other colors has a `grade`, which schema 1 to 15 did not have: `brightness`, `contrast`, `saturation` and `warmth`, each from -1 to 1, and `noGreen` and `noBlue` from 0 to 1, which schema 1 to 18 did not have. `shadows` and `highlights`, from -1 to 1, are missing in schema 1 to 22. 0 changes nothing. `curves`, which schema 1 to 25 did not have, holds up to four curves: `all`, `red`, `green` and `blue`. Each is a list of 2 to 16 points `[from, to]`, from 0 to 1 and sorted by `from`. [grade.hpp](../engine/video/grade.hpp) defines what they do.

A picture clip from a file can have a `look`, which schema 1 to 24 did not have: `file`, the name of a `.cube` file in the folder `looks` of the project, and `strength`, above 0 and up to 1. It changes the colors after the `grade`. The name has no folder in it. [cube.hpp](../engine/video/cube.hpp) defines what it does.

With `"mirrored": true`, left and right of a picture from a file change places. The crop keeps its sides of the canvas. Schema 1 to 28 did not have it.

A picture from a file can have an `edge`, which schema 1 to 29 did not have. `round` is the radius of its corners as a share of half the shorter side of what the crop leaves, `border` the width of a line inside the edge as a share of the height of the canvas, up to 1/2, and `color` the color of that line, 0xRRGGBB as an integer.

A picture clip can have a `crossing`, which schema 1 to 27 did not have: `"wipe-right"`, `"wipe-left"`, `"wipe-down"`, `"wipe-up"`, `"push-right"`, `"push-left"`, `"push-down"` or `"push-up"`. It says how its `crossfade` looks. Without it, the two pictures mix.

A picture clip that is not simply on top of what lies below it has a `blend`, which schema 1 to 21 did not have: `"screen"`, `"add"`, `"multiply"` or `"overlay"`. A clip with a `cover` has none. [compose.cpp](../engine/video/compose.cpp) defines what they do.

An asset is one stream of one media file: its extent in seconds, `file` and `stream`, the position in that file. `file` uses forward slashes. It is relative to the project folder if the file is inside it, so the folder can move as a whole, and absolute otherwise. It is empty for a clip without media. Schema 1 had neither field.

If the edit has markers, `markers` lists them as `[frame, name]`. A name can be empty and has up to 1,000 bytes. Schema 1 to 7 had none.

The editor does not open media from a network path in a project, because opening someone else's project must not contact a server.

The checksum is CRC-64/XZ over every byte before `,\n"checksum"`. It is verified before the content is parsed. It detects accidental damage and does not protect against forgery.

## Journal

One record per line: a decimal checksum, a space and a JSON object with `revision`, `nextId` and `changes`. Each change is `[track, before, after]`, where a missing side is `null`. The checksum continues from the previous record, so records cannot be removed, repeated or reordered unnoticed.

Applying a record requires the exact `before` value and passes the same checks as a new edit. A new generation is written when a journal reaches 16 MiB, and at the first edit of a project with an older schema.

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
