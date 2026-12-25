# Contributing to LibreStory

LibreStory is in early development. The most useful contributions today are tests with real recordings, measurements on other hardware and reviews of the core.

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

The presets also work directly when the tools are on `PATH`: `cmake --preset debug`, `cmake --build --preset debug`, `ctest --preset debug`. Other platforms are not tested yet.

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

Create a project with **New**, then use **Import** or drop files on the window. **Sample** creates a project without media to try the timeline. **Space** plays and pauses. On the timeline: click to select, drag to move, **S** to split, **Delete** to remove, **Shift** with **Delete** to also close the gap, click a gap and **Delete** to close it later, arrow keys to step, wheel to scroll and **Ctrl** with the wheel to zoom.

To keep a copy that starts with a double click, without any of these tools on `PATH`:

```powershell
python -B scripts/package.py
```

This makes `build/package/LibreStory`, about 100 MB with Qt, FFmpeg and their license texts. The script then starts the program for five seconds with a small picture, and refuses the folder if a library comes from elsewhere. You can move the folder as a whole. It has not been tried on another computer yet. Do not pass it on: the [conditions for a release](docs/LICENSE_ANALYSIS.md#distribution-controls) are not met yet.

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

Contributions are accepted under [GPL-3.0-only](LICENSE). Only submit work you have the right to license this way, and state the origin of any adapted code. New dependencies need an entry in the [license analysis](docs/LICENSE_ANALYSIS.md) first.

## Review and releases

The maintainer, @BaptisteT31, reviews and merges. There is no release yet. A release will follow the gates in the [testing strategy](docs/TESTING_STRATEGY.md) and be recorded in the [changelog](CHANGELOG.md).

Ask questions in an issue. Support is best effort. Report vulnerabilities as described in the [security policy](SECURITY.md).
