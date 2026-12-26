# User guide

How to make a first edit with LibreStory, from a recording to a video file. There is no installer yet, so [build the desktop window](../CONTRIBUTING.md#build-the-desktop-window) first. The same page shows how to make a folder that starts with a double click.

In the editor, press `F1` for the full list of keys. To change the language, click its name at the bottom of the window. English, French, German, Italian and Spanish are there, and you can [add another one](../CONTRIBUTING.md#translate-the-interface). This guide uses the English names.

## Make a first edit

1. Click **New project** and choose an empty folder for the project.
2. Click **Import** and choose your recording, or drop the file on the window. The first video sets the size and the frame rate of the edit.
3. Press `Space` or the round button to play and to stop. Click on the timeline, or drag over its times, to go to a place.
4. Click a clip where you want to cut and press `S`.
5. Click the part that you do not want and press `Shift+Delete`. What follows moves back.
6. Click **Export** at the top right, keep **MP4, for sharing** and choose the name of the file.

Every edit is saved at once. The line at the bottom says "All changes saved". `Ctrl+Z` takes an edit back.

LibreStory never changes your recordings. It does not copy them into the project either, so keep them.

## Work on the timeline

Video tracks are above, sound tracks below. A video track covers the ones under it. The picture and the sound of a recording are linked: they are cut, moved and deleted together.

Each clip shows its name, and a video clip also shows small pictures of what it contains. A speed other than normal is written behind the name, and ◀ means that the clip plays backwards.

| To do this | Do that |
|---|---|
| Go to an exact time | Press `G` or click the time, and type `1:15.5`, `+2` for two seconds later or `120f` for a frame |
| Zoom | `Ctrl` and the mouse wheel, `+` and `-`, or the buttons above the track names. `Z` shows the whole edit |
| Move a clip | Drag it. It jumps to nearby cuts, and `Shift` stops that |
| Shorten or extend a clip | Drag its left or right edge, or press `Q` or `W` to bring that edge to the playhead |
| Show other tracks, if they do not all fit | `Shift` and the mouse wheel, or the bar at the right |
| Select several clips | `Ctrl` and a click on each. `Ctrl+A` selects all |
| Copy clips, such as a title or a sound | `Ctrl+C`, then `Ctrl+V` at the playhead. `Ctrl+X` takes them away first. If something is in the way, the copy goes to another track |
| Give other clips the same settings | `Ctrl+C` on the clip that is right, select the others and press `Ctrl+Shift+V`. It copies colors, the color look, place, sound settings or the look of a text, but not the speed, the fades or the volume over time |
| Move a cut and leave the rest in place | Drag the cut with `Alt`, or press `E` to bring it to the playhead |
| Move a clip between its neighbors without leaving a gap | Press `D` or `F` |
| Show another part of the file in the same place | Drag the clip with `Alt`, or press `X` or `C` |
| Hold a picture | Select the clip and press `H` at that moment. Then set **Stands still** |
| Close a gap | Click the gap and press `Delete` |
| Edit picture and sound apart | Right-click the clip and choose **Clip**, then **Unlink** |
| Link them again | Select both and choose **Clip**, then **Link** |
| Hide or mute a track, show or play only that one, or lock it | The eye or the speaker, **S** and the lock beside its name |
| Remember a place | `M` adds a marker. Double-click the marker to name it |

A right click opens a menu with what is possible at that place.

## Improve the sound

Click a sound clip. Its values are at the right, on the tabs **Sound** and **Time**. A picture with a linked sound has both on its tabs.

Drag a slider, or type a number in the box beside it. A value that you changed is orange, and **↺** brings the usual one back. Hold the pointer on a name to read what it does.

- **Loudness:** choose where the video will be shown and click **Set**. All parts of the same recording on the track get the same volume. The value is known once the file was read, which can take a moment for a long one.
- **Rumble:** set **Low cut** to 80 to remove hum from fans and knocks on the desk. Use less for a very deep voice.
- **Fan or hiss:** set **Less noise** to 12. It lowers what is always there and keeps the voice. Do not use it on music, because a long tone counts as noise.
- **Sound of a voice:** **Bass**, **Clarity** and **Treble** raise or lower a part of it. Raise the clarity by 3 for a dull voice.
- **Room, hall or echo:** choose a **Place** under **Space**. 30 is enough for a voice. The sound goes on after the end of a clip, up to the end of the video.
- **Quiet and loud words:** set **Even level** to 50, for a voice that moves away from the microphone. Do this before the loudness.
- **Speed at the end:** the speed changes evenly from **Speed** to this one, for a slow motion that sets in gently. Cut the clip where the change begins and ends (`S`), so that only this part changes. The part after it can then go on at the new speed.
- **Speed:** a faster or slower voice keeps its pitch. Uncheck **Keep the pitch** to hear it change.
- **Volume over time:** check it on a sound, then set **At playhead** at each moment that needs another volume. It changes evenly from one point to the next. The points stay with the file when you cut the clip. Drag a point on the clip to another moment.
- **Music under a voice:** click the music and set **Lower under** to 12. It then goes down whenever another sound is heard, and comes back in longer pauses.
- **Silences:** click **Cut silences…**. The parts that would go are red on the timeline. Change the level until only the pauses are red, then click **Cut them**. Sounds start and stop softly at the cuts, so they do not click.
- **Fades:** drag the two white handles at the top of the selected clip.

The meter beside the picture shows the level of the whole edit.

If a recording has several sounds, such as a game and a microphone, the first one plays. The others are on muted tracks, up to eight sounds in all. Click their speaker to hear them.

If it has several pictures, such as a screen and a camera, the first one fills the canvas. The others are small in the corners, on tracks above, up to four pictures in all. Move or enlarge them, or hide a track with its eye. Deleting one removes the whole recording, unless you **Unlink** the clip first.

## Work on the picture

Click a picture clip, then drag the picture or one of its corners in the preview. Its values are on the tabs **Picture**, **Color** and **Time**.

- **Vertical video:** choose **Vertical 9:16** below the picture, for Shorts, TikTok or Reels. Then select a clip and click **Fill**. The other shapes work the same way. A change of shape is not undone with `Ctrl+Z`: choose the old shape again.
- **Turn and mirror:** set **Rotation** to straighten a picture, or click **Turn by 90°** for a video that was filmed on its side, then **Fill** or **Fit**. **Mirror** swaps left and right in the whole recording, for a camera that shows you the other way round.
- **Round camera:** click **Square** under **Crop** and set **Round corners** to 100. A **Border** makes it stand out, and you choose its color. Lower values only round the corners.
- **Same place for the recording:** once one part of a recording is where you want it, such as your camera in a corner, this button puts all its other parts on the track there.
- **Colors:** **Brightness**, **Contrast**, **Saturation** and **Warmth** change every part of the recording on the track. **Dark parts** and **Light parts** change only the shadows or the sky: raise the dark parts to see more of a dark game.
- **Histogram:** press `V` or the button below the picture to see how bright the picture is. Dark values are at the left. If everything is squeezed together, raise the contrast. If "White" gets orange, bright parts lose their details.
- **Waveform and colors:** the histogram has two more tabs. **Waveform** shows the brightness from the left of the picture to the right, with black at the bottom and white at the top, so you can see which side is too dark. **Colors** shows gray in the middle and strong colors at the edge. If the middle of a gray wall is not there, change **Warmth**. A face should be near the line.
- **Curves:** they change some brightnesses and leave others. Dark parts are at the left of the curve and bright ones at the right. Click the line and drag it up to make that brightness lighter, or down to make it darker. Two points make an S, down at the left and up at the right, for more contrast. **Red**, **Green** and **Blue** do it for one color, for example to put some blue into the shadows. A double click removes a point. With the keyboard, `Page Up` and `Page Down` choose a point, the arrows move it, `Insert` adds one and `Delete` removes it.
- **Look:** a `.cube` file, also called a LUT, gives the recording the colors of a film or turns a flat camera picture into a usual one. It works after the other colors, and **Strength** weakens it. The project keeps a copy of the file.
- **Green screen:** put your camera on a track above the game and set **No green** to 50. Raise it if some green stays, and lower it if parts of you disappear. **No blue** does the same for a blue screen.
- **Fire, smoke or a texture on top:** put it on a track above and choose **Screen** or **Add** under **Blend** to hide its black. **Multiply** hides white, for a drawing on paper, and **Overlay** adds contrast. The lowest track has only black below it, so Multiply makes it black.
- **Text:** `T` adds five seconds of text at the playhead. Write at the right. Choose the font there too, and set **Outline** to about 10 so that the words can be read on any picture. A font belongs to your computer: a project that is opened on another one without it shows another font.
- **Pictures:** import a PNG or JPEG file, such as a logo or a screenshot. It lasts 5 seconds, and you can drag its edges as far as you like. A small one keeps its size, and a transparent one shows what is below it. A picture does not set the size of the edit, so import your video first.
- **Subtitles:** import an `.srt` file like any other file. To write one, export and choose **SRT, only the texts**.
- **Subtitles from speech:** click **Subtitles**. LibreStory listens to the edit and writes what is said on a new track, where you can correct each text. It recognizes French, English and 23 other European languages on its own. Nothing leaves your computer. The first time, the window tells you which free file to download, 669 MB, and checks it. Mute the tracks that should not be heard, such as a game with voices. To hear only a part, mark it with `I` and `O` first.
- **Hide something:** `B` adds a blurred area. Choose **Plain black** for passwords and names, because a weak blur can sometimes be read.
- **Follow something that moves:** check **Move over time**, go to another moment and drag the area there. It moves from one place to the next. **Start and stop gently** makes the movement softer.
- **Crossfade:** put two clips next to each other and set **Crossfade** on the second one. The first one needs more material after its cut in its file, and no fade out. **Transition** below it chooses how the picture changes: a mix, an edge that uncovers the next picture in one of four directions, or a push that moves both pictures. The sound always mixes.

## Export

| Format | Use |
|---|---|
| MP4 | Sharing. H.264 picture and AAC sound |
| MKV | Archives and other editors. Lossless and very large |
| WAV | Only the sound, with 24 bits, up to 4 GB |
| SRT | Only the texts, as subtitles |
| PNG | The picture at the playhead in full quality, for a thumbnail |

**Chapters for YouTube:** press `M` where each chapter begins and double-click the marker to name it. Then click **Project**, choose **Chapters for YouTube…** and click **Copy**. Paste the list into the description of the video.

To export a part, press `I` on its first frame and `O` on its last one before you export. The message at the end tells how loud the whole mix is. Under **Loudness**, you can choose how loud the file gets, such as -14 LUFS for online video. The sound is then measured first, which takes a little longer. You can start another export while one is running. It waits for its turn, and holds the edit as it was when you started it. The file gets its name only when it is complete, so a stopped export never looks like a finished one.

You can work in other programs or minimize the window while an export runs. The computer does not go to sleep on its own until it is done, but the screen may turn off. Closing the lid of a laptop still puts it to sleep.

## Projects and recovery

A project is a folder. Copy the whole folder to back it up, and copy your recordings as well.

- **Recent projects:** the window lists them when it starts. Later they are behind **Project**. A small picture of each is kept in the cache folder of the next point. The list is only on your computer, and **×** takes a project off it without deleting anything.
- **Opening again:** what the editor measured in your sounds is kept in `%LOCALAPPDATA%\LibreStory\LibreStory\cache`, at most 200 MB, so that a project opens faster the next time. It has no sound and no file names, and you can delete that folder.
- **After a crash:** open the project again. The edits that were saved are there.
- **"Damage was found":** the editor shows the last version that it can read and does not change it. Copy the folder before you do anything else.
- **Missing files:** a bar above the picture names the media that was moved or renamed. **Search a folder…** finds files with the same name. **Replace…** takes one with another name.
- **"The project is open in another window":** close the other window first.

If the project folder contains the recordings, you can move it as a whole. Otherwise, use **Search a folder…** after a move to another computer.

## What it cannot do yet

- The only sound effects are the low cut, less noise, the tone, the even level and music that goes down under a voice. HDR recordings are shown and exported with the colors of a usual screen, not as HDR.
- Files on network paths cannot be imported.
- It has been tested on one Windows 11 computer. Keep copies of projects that matter to you.

The [roadmap](../ROADMAP.md) has the order of what comes next. Report problems in an [issue](https://github.com/BaptisteT31/LibreStory/issues), without private recordings.
