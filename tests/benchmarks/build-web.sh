#!/usr/bin/env bash
# Run with the stock Emscripten SDK active. Keep both experiments outside build/web.
set -euo pipefail
cd "$(dirname "$0")/../.."
out=build/interpreter
mkdir -p "$out"
src=$(mktemp -d "$out/source.XXXXXX")
trap 'rm -rf "$src"' EXIT
cp -R CMakeLists.txt engine.json src "$src/"
mkdir "$src/platform"
cp -R platform/web "$src/platform/"
# Parameterize both compilation and linking only in this throwaway source copy.
python3 - "$src/CMakeLists.txt" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
text = path.read_text()
if text.count("-fexceptions") != 2:
    sys.exit("Review the web compile and link exception flags before comparing")
path.write_text(text.replace("-fexceptions", "${eh}"))
PY
for mode in exceptions wasm-exceptions; do
    dir="$out/$mode"
    emcmake cmake -S "$src" -B "$dir" --fresh -G Ninja -DCMAKE_BUILD_TYPE=Release -Deh="-f$mode"
    cmake --build "$dir" --target glyph_web
    em++ -std=c++20 -O3 -DNDEBUG "-f$mode" -Isrc tests/benchmarks/interpreter.cpp \
        "$dir/libglyph_script.a" --embed-file tests/benchmarks/dots/game.glyph@game.glyph \
        -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=1048576 -sMODULARIZE -sEXPORT_NAME=runDots -o "$dir/dots.js"
done
