#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build the part of whisper.cpp that writes down speech with a Parakeet model, as
# static libraries for the speech process. Run it from Git Bash:
#   scripts/build_speech.sh [--download]
# Without --download, the source must already be in build/vendor/speech/whisper.cpp.
# The model is not a part of it. The editor explains where to get it.
set -euo pipefail

compiler="${COMPILER:-/c/Qt/Tools/mingw1310_64/bin}"
cmake="${CMAKE:-/c/Qt/Tools/CMake_64/bin}"
ninja="${NINJA:-/c/Qt/Tools/Ninja}"
root="$(cd "$(dirname "$0")/.." && pwd)"
vendor="$root/build/vendor/speech"
source="$vendor/whisper.cpp"
prefix="$vendor/install"
work="$vendor/work"

version=v1.9.6
commit=96ec4d9823e9d0211944172da35f9f29134af990

mkdir -p "$vendor"
if [[ "${1:-}" == --download ]]; then
    rm -rf "$source"
    git clone --quiet --depth 1 --branch "$version" https://github.com/ggml-org/whisper.cpp "$source"
fi
[[ "$(git -C "$source" rev-parse HEAD)" == "$commit" ]] || { echo "This is not whisper.cpp $version" >&2; exit 1; }
[[ -z "$(git -C "$source" status --porcelain)" ]] || { echo "The source of whisper.cpp was changed" >&2; exit 1; }
export PATH="$compiler:$cmake:$ninja:$PATH"

# ggml uses three names that the headers of MinGW-w64 11 do not have yet.
mkdir -p "$work"
cat >"$work/missing.h" <<'HEADER'
#include <windows.h>
#ifndef THREAD_POWER_THROTTLING_CURRENT_VERSION
#define THREAD_POWER_THROTTLING_CURRENT_VERSION 1
#define THREAD_POWER_THROTTLING_EXECUTION_SPEED 1
typedef struct { ULONG Version, ControlMask, StateMask; } THREAD_POWER_THROTTLING_STATE;
#endif
HEADER

# For every x86 processor since about 2013. The one that builds must not decide.
cmake -S "$source" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
    -DGGML_NATIVE=OFF -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON -DGGML_BMI2=ON -DGGML_OPENMP=OFF \
    -DWHISPER_BUILD_TESTS=OFF -DWHISPER_BUILD_EXAMPLES=OFF -DWHISPER_BUILD_SERVER=OFF \
    "-DCMAKE_C_FLAGS=-include \"$(cygpath -m "$work/missing.h")\"" >"$work/build.log" 2>&1 || { tail -40 "$work/build.log"; exit 1; }
cmake --build "$work/build" --target parakeet >>"$work/build.log" 2>&1 || { tail -40 "$work/build.log"; exit 1; }

rm -rf "$prefix"
mkdir -p "$prefix/lib" "$prefix/include"
cp "$work/build/src/libparakeet.a" "$prefix/lib/"
for name in ggml ggml-cpu ggml-base; do cp "$work/build/ggml/src/$name.a" "$prefix/lib/lib$name.a"; done
cp "$source/include/parakeet.h" "$source"/ggml/include/{ggml,ggml-cpu,ggml-backend,ggml-alloc}.h "$prefix/include/"
cp "$source/LICENSE" "$prefix/"
rm -rf "$work"
echo "Installed in $prefix"
