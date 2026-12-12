#!/usr/bin/env bash
# Run with the stock Emscripten SDK active. Keep both experiments outside build/web.
set -euo pipefail
cd "$(dirname "$0")/../.."
out=build/interpreter
for mode in exceptions wasm-exceptions; do
    dir="$out/$mode"
    native=ON
    if [[ "$mode" == exceptions ]]; then native=OFF; fi
    emcmake cmake -S . -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DGLYPH_WEB_WASM_EXCEPTIONS="$native"
    cmake --build "$dir" --target glyph_web
    em++ -std=c++20 -O3 -DNDEBUG "-f$mode" -Isrc tests/benchmarks/interpreter.cpp \
        "$dir/libglyph_script.a" --embed-file tests/benchmarks/dots/game.glyph@game.glyph \
        -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=1048576 -sMODULARIZE -sEXPORT_NAME=runDots -o "$dir/dots.js"
done
