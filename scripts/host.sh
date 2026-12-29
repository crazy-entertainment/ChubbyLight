#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")"
out=$(cd ../../.devtools/ChubbyLight && pwd)
deps="$out/build/sunshine/_deps"
src="$out/src/sunshine"
build="$out/cmake-build-host"
export BRANCH=main BUILD_VERSION=2026.914.233613 COMMIT=63d35f7
export PROCESSOR_ARCHITECTURE=AMD64 ProgramFiles='C:\Program Files' ProgramW6432='C:\Program Files' ProgramData='C:\ProgramData' SystemRoot='C:\Windows'
export USERPROFILE="$(cygpath -w "$HOME")"
export APPDATA="$USERPROFILE\\AppData\\Roaming" LOCALAPPDATA="$USERPROFILE\\AppData\\Local"
export PATH="$PATH:/c/Program Files/nodejs"
export TMP="$(cygpath -m "$out/tmp")" TEMP="$(cygpath -m "$out/tmp")"
mkdir -p "$out/tmp"
if [[ ! -f "$deps/ffmpeg/lib/libavcodec.a" ]]; then
    archive="$out/tmp/Windows-AMD64-ffmpeg.tar.gz"
    curl -fL https://github.com/LizardByte/build-deps/releases/download/v2026.910.121303/Windows-AMD64-ffmpeg.tar.gz -o "$archive"
    echo "ee79a7a295e8fbd24305a3f4ec94a06f550e0b52f49cb1c4535f649e2dd8b234  $archive" | sha256sum -c -
    mkdir -p "$deps"
    tar -xzf "$archive" -C "$deps"
fi
# Without .NET Sunshine doesn't download the tool for its own installer on every build.
args=("-DDOTNET_EXECUTABLE=")
if [[ -d "$deps/boost-src" ]]; then
    args+=("-DFETCHCONTENT_SOURCE_DIR_BOOST=$(cygpath -m "$deps/boost-src")")
fi
for dep in nv_codec_headers_{11,12,13,13_1}; do
    if [[ -d "$deps/$dep-src" ]]; then
        args+=("-DCPM_${dep}_SOURCE=$(cygpath -m "$deps/$dep-src")")
    fi
done
env 'ProgramFiles(x86)=C:\Program Files (x86)' cmake -G Ninja -S "$src" -B "$build" \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_DOCS=OFF -DBUILD_TESTS=OFF \
    -DSUNSHINE_ICON_PATH="$(cygpath -am ../client/ui/art/ChubbyLight.ico)" \
    -DSUNSHINE_ASSETS_DIR=assets -DSUNSHINE_ENABLE_TRAY=OFF \
    -DFFMPEG_PREPARED_BINARIES="$(cygpath -m "$deps/ffmpeg")" "${args[@]}"
ninja -C "$build" -j"${CHUBBY_JOBS:-2}" sunshine
