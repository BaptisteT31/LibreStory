# Contributing to LibreStory

LibreStory is in early development and open to contributions of every size. You do not need to write C++ to help. Everyone follows the [code of conduct](CODE_OF_CONDUCT.md).

## Ways to help

| You want to | Do this |
|---|---|
| Try it on your computer | Build it, make an edit with your own recordings, and open a **Test report**. AMD graphics cards and other computers matter most, because only one laptop has been tested. |
| Report a bug | Open a **Bug report** with the steps. |
| Suggest a feature | Read the [roadmap](ROADMAP.md), then open a **Proposal**. |
| Improve the documentation | Open a pull request. Small fixes need no issue. |
| Translate the interface | Correct a language or [add one](#translate-the-interface). |
| Write code | Follow [your first change](#your-first-change). |

All of these start from [a new issue](https://github.com/BaptisteT31/LibreStory/issues/new/choose) or a pull request. Please write in English if you can. French is fine too.

## Your first change

1. For anything larger than a small fix, open an issue first and say that you want to work on it. This avoids work that cannot be merged.
2. Fork the repository, clone your fork and create a branch from `main`.
3. [Build and run the tests](#build-and-test-on-windows). The core needs neither Qt nor FFmpeg, so it is the easiest place to start.
4. Make the change and its test, following the [rules for changes](#rules-for-changes).
5. Add yourself to [AUTHORS](AUTHORS), and a line to the [changelog](CHANGELOG.md) if users will notice the change.
6. Open a pull request against `main` and fill in its template. It is fine to open a draft early to ask for advice.

No checks run on GitHub yet. Run `ctest` yourself and put the result in the pull request.

## Where things are

| Folder | Contents |
|---|---|
| `core/` | Time, edit commands, render plans and the project format. Standard C++ only. |
| `engine/` | Reading, mixing, composing and writing media, with FFmpeg |
| `platform/` | What depends on the operating system. Only Windows for now. |
| `workers/` | The separate process that reads media files |
| `apps/` | The desktop editor and the headless runner |
| `tests/` | Tests, in folders named after what they check |
| `scripts/` | Build, packaging and repository checks |
| `docs/` | User guide, design, measurements and decisions |
| `experiments/` | Trials that came before the editor. They are not part of it. |

## Translate the interface

Each file in [apps/desktop/languages](apps/desktop/languages) is one language, named after its code: `librestory_fr.ts` is French. The program finds them by itself, so a new language needs no code.

1. Create the file, here for Portuguese. This needs [Qt](#build-the-desktop-window) for its tool `lupdate`.

   ```powershell
   python scripts/translations.py --add pt
   ```

2. Open the file with Qt Linguist, which comes with Qt, or with any text editor. Write each translation between `<translation>` and `</translation>`, and remove `type="unfinished"`. A text without a translation is shown in English, so you can start with a part.
3. Keep `%1`, `%2` and `%n`. The program puts names and numbers there, and you can change their order. A text with `%n` has one line for each plural of your language.
4. Keep the words short for the names of buttons and values, because they have little room.
5. Build the desktop window and choose the language at the bottom of the window. Run `ctest`, which finds a lost `%1`, and open a pull request.

To correct a language, change its file. If you do not use Git, open an issue with the text and your correction.

**When you write code:** write each text for people in English inside `qsTr()` in QML or `tr()` in C++. Use whole sentences with `%1`, and never join pieces, because the order of the words differs. Use `%n` for counts. Then run `python scripts/translations.py`, which adds the new texts to every file. Translate those that you can. The others stay in English until somebody does, and `scripts/package.py` lists them, so that a release has no gap.

## Build and test on Windows

You need these tools. Nothing is downloaded by the build.

| Tool | Tested version | Default location |
|---|---|---|
| CMake | 3.29.3, at least 3.25 | `C:\Qt\Tools\CMake_64` |
| Ninja | 1.12.0 | `C:\Qt\Tools\Ninja` |
| GCC (MinGW-w64, POSIX threads, SEH) | 13.1.0 | `C:\Qt\Tools\mingw1310_64` |
| Python | 3.10 or later | on `PATH` |

The [Qt online installer](https://doc.qt.io/qt-6/get-and-install-qt.html) offers the first three under its developer tools. Qt itself is not needed for the core.

```powershell
./scripts/build.ps1
```

This builds and tests the debug and release configurations in `build/`. Use `-Fresh` to configure again from nothing, and `-Tools` or `-Compiler` for other locations.

The presets also work directly when the tools are on `PATH`: `cmake --preset debug`, `cmake --build --preset debug`, `ctest --preset debug`. The project does not configure on Linux or macOS yet, because `platform/` only has a Windows layer.

## Build the desktop window

This also needs Qt 6.8.1 for MinGW, by default in `C:\Qt\6.8.1\mingw_64`, and the FFmpeg libraries from the [next section](#build-the-media-engine). Use `-Qt` for another Qt location.

```powershell
./scripts/build.ps1 -Desktop
```

Start it with the Qt, compiler and FFmpeg libraries on `PATH`:

```powershell
$env:PATH = "$PWD\build\vendor\ffmpeg\bin;C:\Qt\6.8.1\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin;$env:PATH"
./build/release/apps/desktop/librestory.exe
```

Create a project with **New project**, then use **Import** or drop files on the window. **Sample…** in the **Project** menu creates a project without media to try the timeline. **Space** plays and pauses. On the timeline: click to select, drag to move, **S** to split, **Delete** to remove, **Shift** with **Delete** to also close the gap, click a gap and **Delete** to close it later, arrow keys to step, wheel to scroll and **Ctrl** with the wheel to zoom.

To keep a copy that starts with a double click, without any of these tools on `PATH`:

```powershell
python -B scripts/package.py
```

This makes `build/package/LibreStory`, about 100 MB with Qt, FFmpeg and their license texts. The script then starts the program for five seconds with a small picture, and refuses the folder if a library comes from elsewhere. You can move the folder as a whole. With the speech model in `build/vendor/speech/models`, it also contains that and takes about 750 MB. It has not been tried on another computer yet. Do not pass it on: the [conditions for a release](docs/LICENSE_ANALYSIS.md#distribution-controls) are not met yet.

The window test runs without a display or a GPU. It sends events to its own window only.

## Build the media engine

LibreStory uses its own reduced FFmpeg: shared and static libraries under LGPL 2.1 or later, local files only, made with the same compiler as Qt. Build it once from Git Bash. It takes 10 to 15 minutes, mostly for its configuration step.

```sh
scripts/build_ffmpeg.sh --download
```

This downloads FFmpeg 9.1 and NASM 2.16.03 from their official sites and checks their SHA-256. Leave out `--download` if both archives are already in `build/vendor/download`. Then build with the engine:

```powershell
./scripts/build.ps1 -Media
```

`media.reader` and `media.audio` make their own files. `media.codecs` also needs an `ffmpeg` program with x264 and x265 on `PATH` to make files in other formats, and is skipped without it. The product never uses that program.

## Build the speech process

This is optional. Without it, the editor cannot write subtitles from speech. It takes about two minutes:

```sh
scripts/build_speech.sh --download
```

This gets the source of whisper.cpp 1.9.6 from GitHub, checks its commit and builds the part that runs Parakeet models. Then run CMake again. The model itself is a file of 669 MB: the window **Subtitles from speech** has the link and checks its SHA-256. `speech.words` also hears a real voice if that file is in `build/vendor/speech/models`.

## Try the headless runner

`librestory-headless` reads edit commands and prints the result. It needs no Qt, GPU or media.

```powershell
"sequence 25 48000","asset 0 10","track video","insert 2 1 0 50 0 1 forward 0","split 3 20","dump" | ./build/release/apps/headless/librestory-headless.exe
```

Run it with `--help` for the command list.

## Rules for changes

- Work on a branch and open a pull request against `main`. Keep one subject per pull request.
- Use [Conventional Commits](https://www.conventionalcommits.org/) in English. Explain why in the body when it is not obvious.
- A behavior change needs a test that fails without it. Never relax a limit or a reference to make a test pass.
- Report unfavorable measurements too, with the hardware, versions and command.
- The core must not depend on Qt, FFmpeg, a GPU or the network. The `repository.layers` test checks this.
- Warnings are errors. Follow the style of the file you edit. `.editorconfig` holds the basics.
- A change to an accepted decision needs a new [decision record](docs/adr/README.md).

`ctest` runs every check, including `repository.files`, which verifies license headers, text format, links between documents, file sizes and common secret formats.

## Media, privacy and licenses

Do not commit footage, recordings, project files or binaries. Tests generate their own material.

Contributions are accepted under [GPL-3.0-only](LICENSE). You keep the copyright on your work, and there is no agreement to sign. Only submit work you have the right to license this way, and state the origin of any adapted code. New dependencies need an entry in the [license analysis](docs/LICENSE_ANALYSIS.md) first.

## Review and releases

The maintainer, @BaptisteT31, reviews and merges. There is no release yet. A release will follow the gates in the [testing strategy](docs/TESTING_STRATEGY.md) and be recorded in the [changelog](CHANGELOG.md).

Ask questions in an issue. Support is best effort. Report vulnerabilities as described in the [security policy](SECURITY.md).
