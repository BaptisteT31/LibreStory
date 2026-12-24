# Changelog

Notable changes to LibreStory. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/). There is no release yet.

## Unreleased

### Added

- Headless core: exact rational time, linked edit commands with bounded undo, immutable render plans, request cancellation and byte-bounded leases.
- Project storage with two generations, a checksummed journal and recovery. See the [format](docs/PROJECT_FORMAT.md).
- Media engine: file analysis, exact pictures by time and exact sound by sample, on a reduced FFmpeg 9.1 build.
- D3D11VA decoding for the preview, with a return to the CPU if the GPU refuses or fails.
- A first desktop window that imports media, shows the exact picture at the playhead, edits the timeline and plays it.
- Media files are read in a separate process. A crash or a hang there is an error message, not the end of the editor.
- That process runs in a sandbox, and always ends with the editor. It can read the media files that the editor gives it, and no other file, no network and no other program.
- Playback with sound. The sound device is the clock, and clips of any sample rate and speed are mixed.
- Position, scale, crop and opacity for each picture, and a canvas size that the first import sets. The window edits them in percent.
- A button that adds a video track, and clips that can be dragged to another track of the same kind.
- Video tracks are decoded at the same time, each in its own media process.
- The preview shows every video track, with these placements. Opacity mixes light, not coded values.
- Decoded pictures come through memory that both processes share. A 4K export takes about half the time.
- Export to an MP4 file (H.264 and AAC) or a lossless MKV file (FFV1 and 24-bit FLAC), with a choice of size, quality and part. The keys I and O mark a part. The file gets its name only when it is complete.
- Text on the picture, with its size, its color and a dark background. It moves, fades and crossfades like any picture.
- Subtitles: an SRT file becomes texts on a new track, and the texts can be exported as SRT.
- Missing media files are named. They can be searched for in a folder, or replaced by a file with another name. A file that does not fit is refused.
- Markers with names on the timeline. Clips snap to them, and Ctrl with the arrow keys goes from one to the next.
- Hide a part of the picture under a blur or plain black, for as long as its clip lasts.
- Silences can be found by level and length, checked on the timeline and cut in one edit, together with the linked picture.
- A sound level meter. Sound that would exceed full scale is lowered smoothly instead of being cut off.
- Volume for each sound, and fades for sounds and pictures.
- Balance between the left and the right side for each sound.
- The loudness of a recording in LUFS, and a button that sets its volume for online video, podcasts or television.
- Slide: a clip moves between its neighbors, which give way.
- The loudness of the whole mix, after an export.
- Several exports, one after the other.
- A change of speed keeps the pitch of the sound, unless you uncheck it. Projects are written as schema 17.
- Brightness, contrast, saturation and warmth of a picture.
- Music that goes down while a voice is heard.
- Movements that start and stop gently.
- Export the sound alone as WAV, and see about how long an export still takes.
- An even level that raises quiet words and lowers loud ones, but not the noise in pauses. Projects are written as schema 13.
- A low cut that removes rumble below a voice.
- Go to a time or a frame by typing it.
- Move a cut between two clips, or the content of a clip, while everything else stays in place.
- Tracks scroll when they do not all fit in the window.
- A [user guide](docs/USER_GUIDE.md) for a first edit.
- A whole edit with the keyboard: select, move, trim, go from cut to cut and zoom. F1 lists the keys.
- Several clips can be selected with Ctrl and a click, then moved or deleted together. Pictures and sounds can be linked and separated.
- A menu for the right button on the timeline.
- Panels that can be resized. The sizes are kept for the next start.
- Pictures, texts and covers that move and change size over time, for example a blur that follows a face.
- Import of every sound in a file, up to eight. The first one plays, and the others are on muted tracks.
- A list of the media files of the project, to use one again at the playhead.
- One button gives every text on a track the look and the place of the selected one.
- Buttons that fit a picture into the canvas or fill the canvas with it.
- Choice of the sound device for playback. If it is disconnected, the default device goes on.
- Fix a picture that could not be read after an earlier request for the same file was cancelled.
- Fix a save that failed when another program, such as a virus scanner, held the new file for a moment.
- Fix colors that lay half a pixel beside the light, in the preview and in exported files.
- Exports start slightly sooner.
- Fix a few columns too many at the left of cropped videos that the CPU decodes.
- Speed from 10 to 1000 percent and playing backwards, for a clip with its linked clips. A longer clip pushes what follows.
- Mute, solo and lock each track. Muted pictures are hidden, also in the export.
- Sound clips show how loud they are over time.
- Clips and their edges jump to nearby cuts, the playhead and the marks when they are dragged. Hold Shift to move freely.
- Click an empty part of a track and press Delete to close it.
- Export 4K faster, by using the memory of pictures again.
- Mix pictures on several processor cores. Transparency and crossfades are about two to four times faster.
- Pictures that the GPU decodes are also converted on the GPU. A 4K picture is ready several times faster.
- Delete a clip and close its gap with Shift and Delete, or the **Ripple delete** button. What follows on the same tracks moves back with its linked clips.
- Set the fades of the selected clip by dragging the two handles at its top.
- Shorten and extend clips by dragging their edges in the timeline.
- Move and resize the selected picture with the mouse in the preview.
- Crossfades between two neighboring clips, for pictures and sounds.
- Project format 6. Formats 1 to 5 still open.
- `librestory-headless`, a runner that applies edit commands and prints plans.
- CMake build with debug and release presets, native tests and an independent Python model that checks random edits.
- Architecture decision records 001 to 006.
- Contributor guide, security policy and repository checks.
- Phase 1 experiments and results.
