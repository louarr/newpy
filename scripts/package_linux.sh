#!/usr/bin/env bash
# NewPy Linux x86_64 Release Packager
# Packages build/newpyc, std/, libnewpy_rt.a, docs/, and examples/ into dist/newpy-<ver>-linux-x86_64.tar.gz.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${1:-$ROOT/build}"
DIST_DIR="$ROOT/dist"

NEWPYC="$BUILD_DIR/newpyc"
if [[ ! -x "$NEWPYC" ]]; then
    echo "error: $NEWPYC not found. Build newpyc first: cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build" >&2
    exit 1
fi

VER="$("$NEWPYC" --version | sed -nE 's/.*newpyc[[:space:]]+([0-9]+\.[0-9]+\.[0-9]+).*/\1/p')"
VER="${VER:-0.47.0}"

BUNDLE="newpy-${VER}-linux-x86_64"
STAGE="$DIST_DIR/$BUNDLE"
rm -rf "$STAGE"
mkdir -p "$STAGE/bin/std" "$STAGE/lib"

cp -f "$NEWPYC" "$STAGE/bin/newpyc"
chmod +x "$STAGE/bin/newpyc"
cp -f "$ROOT"/std/*.np "$STAGE/bin/std/"

if [[ -f "$BUILD_DIR/libnewpy_rt.a" ]]; then
    cp -f "$BUILD_DIR/libnewpy_rt.a" "$STAGE/lib/libnewpy_rt.a"
elif [[ -f "$BUILD_DIR/runtime/libnewpy_rt.a" ]]; then
    cp -f "$BUILD_DIR/runtime/libnewpy_rt.a" "$STAGE/lib/libnewpy_rt.a"
fi

cp -r "$ROOT/docs" "$STAGE/docs"
cp -r "$ROOT/examples" "$STAGE/examples"
cp -f "$ROOT/README.md" "$STAGE/README.md"
if [[ -f "$ROOT/LICENSE" ]]; then
    cp -f "$ROOT/LICENSE" "$STAGE/LICENSE"
fi

mkdir -p "$DIST_DIR"
TARBALL="$DIST_DIR/${BUNDLE}.tar.gz"
rm -f "$TARBALL"
tar -C "$DIST_DIR" -czf "$TARBALL" "$BUNDLE"

(cd "$DIST_DIR" && sha256sum "${BUNDLE}.tar.gz" > "${BUNDLE}.sha256")
echo "=== Done: $TARBALL ($(du -h "$TARBALL" | cut -f1)) ==="
cat "$DIST_DIR/${BUNDLE}.sha256"
