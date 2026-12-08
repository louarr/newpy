#!/usr/bin/env bash
# Builds native/lib/libcounter.so (Linux) or libcounter.dylib (macOS).
set -euo pipefail
NATIVE_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
LIB_DIR="$NATIVE_DIR/lib"
mkdir -p "$LIB_DIR"

CC="${CC:-cc}"
if [[ "$(uname -s)" == "Darwin" ]]; then
    OUT="$LIB_DIR/libcounter.dylib"
    "$CC" -std=c11 -O2 -Wall -Wextra -dynamiclib -fPIC "$NATIVE_DIR/counter.c" -o "$OUT"
else
    OUT="$LIB_DIR/libcounter.so"
    "$CC" -std=c11 -O2 -Wall -Wextra -shared -fPIC "$NATIVE_DIR/counter.c" -o "$OUT"
fi
echo "Built: $OUT"
