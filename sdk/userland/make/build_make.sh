#!/usr/bin/env bash
# Reproducible static-PIE x86-64 musl Ring-3 ELF64 build script for GNU Make 4.4.1
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
BUILD_DIR="${MAKE_BUILD_DIR:-/tmp/make_build}"
MAKE_VER="4.4.1"
TARBALL="make-${MAKE_VER}.tar.gz"
URL="https://ftp.gnu.org/gnu/make/${TARBALL}"
SRC_DIR="$BUILD_DIR/make-${MAKE_VER}"
OUT_DIR="$REPO_ROOT/build/userland"
OUT_ELF="${1:-$OUT_DIR/make.elf}"

export PATH="$HOME/arctian-toolchain/host/bin:$PATH"

mkdir -p "$BUILD_DIR" "$(dirname "$OUT_ELF")"

if [ ! -f "$BUILD_DIR/$TARBALL" ]; then
    echo "[MAKE] Downloading $URL..."
    curl -fSL --retry 3 "$URL" -o "$BUILD_DIR/$TARBALL"
fi

if [ ! -d "$SRC_DIR" ]; then
    echo "[MAKE] Extracting $TARBALL..."
    tar -xzf "$BUILD_DIR/$TARBALL" -C "$BUILD_DIR"
fi

cd "$SRC_DIR"
if [ ! -f "$SRC_DIR/Makefile" ]; then
    echo "[MAKE] Configuring GNU Make $MAKE_VER with arctian-cc..."
    CC="$CC" CFLAGS="-O2" ./configure --disable-nls --without-guile
fi

echo "[MAKE] Building GNU Make $MAKE_VER (make -j4)..."
make -j4

cp -f "$SRC_DIR/make" "$OUT_ELF"
strip --strip-all "$OUT_ELF"

SZ="$(stat -c%s "$OUT_ELF")"
INTERP="$(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)"
NEEDED="$(readelf -d "$OUT_ELF" 2>/dev/null | grep -c 'NEEDED' || true)"
TEXTREL="$(readelf -d "$OUT_ELF" 2>/dev/null | grep -c 'TEXTREL' || true)"

echo "[MAKE] make.elf: ${SZ} bytes | PT_INTERP=${INTERP} | NEEDED=${NEEDED} | TEXTREL=${TEXTREL}"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:'

if [ "$INTERP" -ne 0 ] || [ "$NEEDED" -ne 0 ] || [ "$TEXTREL" -ne 0 ]; then
    echo "[MAKE] ERROR: make.elf is not a clean static-PIE ELF64!" >&2
    exit 1
fi
