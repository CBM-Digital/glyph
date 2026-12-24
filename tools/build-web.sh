#!/usr/bin/env bash
# Build the stock browser player from any working directory.
set -eo pipefail
cd "$(dirname "$0")/.."
wasm_exceptions=ON
usage() {
    echo "Usage: tools/build-web.sh [--no-wasm-exceptions]"
    echo "Use --no-wasm-exceptions for browsers without native Wasm exception handling."
}
if (( $# > 1 )); then usage >&2; exit 2; fi
case "${1-}" in
    "") ;;
    --no-wasm-exceptions) wasm_exceptions=OFF ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
esac
version=4.0.23
revision=c0bb220cb6e6f4e0fabb6f6db9efd53390ef5e56
for tool in cmake ninja python3; do
    command -v "$tool" >/dev/null || { echo "Missing required tool: $tool" >&2; exit 1; }
done
pinned() {
    command -v emcmake >/dev/null && emcc --version 2>/dev/null |
        awk -v v="$version" 'NR==1 { for(i=1;i<=NF;i++) if($i==v || $i==v "-git") ok=1 } END { exit !ok }'
}
if ! pinned; then
    sdk="$PWD/build/emsdk-$version"
    if [[ ! -d "$sdk/.git" ]]; then
        if [[ ${GLYPH_OFFLINE:-} == 1 ]]; then echo "Missing cached emsdk" >&2; exit 1; fi
        git clone --depth 1 --branch "$version" https://github.com/emscripten-core/emsdk.git "$sdk"
    fi
    if [[ $(git -C "$sdk" rev-parse HEAD) != "$revision" ]]; then
        echo "Expected emsdk $revision in $sdk" >&2
        exit 1
    fi
    unset EM_CONFIG EM_CACHE EMSDK
    if [[ ! -x "$sdk/upstream/emscripten/emcc" || ! -f "$sdk/.emscripten" ]]; then
        if [[ ${GLYPH_OFFLINE:-} == 1 ]]; then echo "Missing active emsdk" >&2; exit 1; fi
        "$sdk/emsdk" install "$version"
        "$sdk/emsdk" activate "$version"
    fi
    source "$sdk/emsdk_env.sh"
    pinned || { echo "Could not activate Emscripten $version" >&2; exit 1; }
fi
if [[ ${GLYPH_OFFLINE:-} == 1 ]]; then
    export EM_FROZEN_CACHE=1
elif [[ $wasm_exceptions == ON ]]; then
    # In 4.0.23 native EH selects libfreetype-legacysjlj.a, but SDL_ttf's
    # nested compiler needs libfreetype.a while its parent holds the cache lock.
    embuilder build sysroot freetype
fi
emcmake cmake -S . -B build/web -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DGLYPH_WEB_WASM_EXCEPTIONS="$wasm_exceptions"
python3 tools/player_build.py
python3 tools/media_notices.py web build/web/player/Notices "$(em-config PORTS)" "$(em-config EMSCRIPTEN_ROOT)"
