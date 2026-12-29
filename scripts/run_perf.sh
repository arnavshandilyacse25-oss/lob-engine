#!/usr/bin/env bash
set -euo pipefail

OPS="${1:-250000}"
BUILD_DIR="${2:-build}"

if [[ $# -lt 2 && ! -x "$BUILD_DIR/lob_latency" && -x "build-linux/lob_latency" ]]; then
    BUILD_DIR="build-linux"
fi

BIN="$BUILD_DIR/lob_latency"

if [[ ! -x "$BIN" ]]; then
    echo "Binary not found at $BIN. Build Release first:"
    echo "  cmake -S . -B $BUILD_DIR -DCMAKE_BUILD_TYPE=Release && cmake --build $BUILD_DIR --parallel"
    exit 1
fi

echo "Running perf stat on $BIN ($OPS ops)..."
perf stat -e cycles,instructions,cache-references,cache-misses,branches,branch-misses \
    "$BIN" "$OPS" --rdtsc
