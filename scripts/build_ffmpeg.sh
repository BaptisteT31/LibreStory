#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build the reduced LGPL FFmpeg that LibreStory uses, with the compiler that Qt
# uses. The editor loads the DLLs. The media process contains the static
# libraries, because its sandbox cannot load DLLs. Run it from Git Bash:
#   scripts/build_ffmpeg.sh [--download]
# Without --download, both archives must already be in build/vendor/download.
set -euo pipefail

compiler="${COMPILER:-/c/Qt/Tools/mingw1310_64/bin}"
root="$(cd "$(dirname "$0")/.." && pwd)"
archives="$root/build/vendor/download"
prefix="$root/build/vendor/ffmpeg"
# FFmpeg cannot be configured in a path that contains spaces.
work="${WORK:-$(cygpath -u "$(cygpath -d "$TEMP")")/librestory-ffmpeg}"

ffmpeg=ffmpeg-9.1
# Release signature checked against key FCF986EA15E6E293A5644F10B4322F04D67658D8.
ffmpeg_sha256=1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433
nasm=nasm-2.16.03
nasm_sha256=3ee4782247bcb874378d02f7eab4e294a84d3d15f3f6ee2de2f47a46aa7226e6

mkdir -p "$archives"
if [[ "${1:-}" == --download ]]; then
    curl -fL -o "$archives/$ffmpeg.tar.xz" "https://ffmpeg.org/releases/$ffmpeg.tar.xz"
    curl -fL -o "$archives/$nasm-win64.zip" "https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/win64/$nasm-win64.zip"
fi
(cd "$archives" && sha256sum --check - <<SUMS
$ffmpeg_sha256  $ffmpeg.tar.xz
$nasm_sha256  $nasm-win64.zip
SUMS
)
case "$work" in *" "*) echo "Set WORK to a folder without spaces" >&2; exit 1 ;; esac

rm -rf "$work"
mkdir -p "$work/tmp"
export TMPDIR="$work/tmp" # configure cannot use a path with backslashes
tar -xf "$archives/$ffmpeg.tar.xz" -C "$work"
unzip -q "$archives/$nasm-win64.zip" -d "$work"
export PATH="$compiler:$work/$nasm:$PATH"

list() { local kind="$1"; shift; printf -- "--enable-$kind=%s " "$@"; }
components="$(list decoder h264 hevc vp9 av1 mpeg4 mpeg2video prores ffv1 mjpeg rawvideo \
    aac mp3float flac alac opus vorbis ac3 eac3 pcm_s16le pcm_s16be pcm_s24le pcm_s24be pcm_s32le pcm_f32le) \
$(list encoder mpeg4 ffv1 prores_ks h264_mf hevc_mf aac flac pcm_s16le pcm_s24le pcm_f32le) \
$(list demuxer mov matroska wav flac mp3 ogg aac mpegts avi) \
$(list muxer mov mp4 matroska wav flac) \
$(list parser h264 hevc vp9 av1 mpeg4video mpegvideo mjpeg aac aac_latm mpegaudio flac opus vorbis ac3) \
$(list bsf h264_mp4toannexb hevc_mp4toannexb aac_adtstoasc extract_extradata vp9_superframe av1_frame_split) \
$(list hwaccel h264_d3d11va2 hevc_d3d11va2 vp9_d3d11va2 av1_d3d11va2 h264_d3d11va hevc_d3d11va vp9_d3d11va av1_d3d11va)"

cd "$work/$ffmpeg"
# No GPL or nonfree part, no network, no external codec library, local files only.
# shellcheck disable=SC2086
./configure --prefix="$work/install" --target-os=mingw32 --arch=x86_64 --cc=gcc \
    --enable-shared --enable-static --disable-programs --disable-doc --disable-debug \
    --disable-autodetect --disable-network --disable-everything --disable-avdevice --disable-avfilter \
    --enable-w32threads --enable-d3d11va --enable-mediafoundation \
    --enable-protocol=file $components --extra-ldflags=-static-libgcc
grep -q '^#define CONFIG_GPL 0' config.h
grep -q '^#define CONFIG_NONFREE 0' config.h
mingw32-make -j"$(nproc)" >make.log 2>&1 || { tail -40 make.log; exit 1; }
# The libavutil header list exceeds the command length of mingw32-make, so its
# headers are copied here. Every other target must succeed.
mingw32-make install-libs >>make.log 2>&1 || { tail -40 make.log; exit 1; }
for library in libavutil libavcodec libavformat libswscale libswresample; do
    [[ -f "$library/$library.a" ]] || mingw32-make "$library/$library.a" >>make.log 2>&1 || { tail -40 make.log; exit 1; }
    cp "$library/$library.a" "$work/install/lib/"
    mkdir -p "$work/install/include/$library"
    # HEADERS is a backslash-continued list at the top of each Makefile.
    awk '/^HEADERS[ =]/ {on = 1} on {print} on && !/\\$/ {exit}' "$library/Makefile" |
        tr -d '\\' | sed 's/^HEADERS *=//' | tr -s ' \n' '\n' |
        while read -r header; do [[ -z "$header" ]] || cp "$library/$header" "$work/install/include/$library/"; done
done
cp libavutil/avconfig.h libavutil/ffversion.h "$work/install/include/libavutil/"

rm -rf "$prefix"
mkdir -p "$prefix"
cp -r "$work/install/." "$prefix/"
cp COPYING.LGPLv2.1 LICENSE.md "$prefix/"
grep FFMPEG_CONFIGURATION config.h | sed "s|$work|WORK|g" >"$prefix/configuration.txt"
rm -rf "$work"
echo "Installed in $prefix"
