#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
OBJ_DIR="$REPO_ROOT/build/sdl"
OUT_LIB="$SCRIPT_DIR/libarctian_sdl2.a"
OUT_DEMO="$REPO_ROOT/build/userland/sdl_demo.elf"

export PATH="$HOME/arctian-toolchain/host/bin:$PATH"

mkdir -p "$OBJ_DIR" "$REPO_ROOT/build/userland"

echo "[SDL2] Compiling arctian_sdl2.c..."
"$CC" -O2 -std=c11 -Wall -Wextra -Werror \
    -ffunction-sections -fdata-sections \
    -I"$SCRIPT_DIR/include" \
    -c "$SCRIPT_DIR/src/arctian_sdl2.c" \
    -o "$OBJ_DIR/arctian_sdl2.o"

echo "[SDL2] Archiving $OUT_LIB..."
rm -f "$OUT_LIB"
ar rcs "$OUT_LIB" "$OBJ_DIR/arctian_sdl2.o"

echo "[SDL2] Building showcase app -> $OUT_DEMO..."
"$CC" -O2 -std=c11 -Wall -Wextra -Werror \
    -ffunction-sections -fdata-sections \
    -I"$SCRIPT_DIR/include" \
    "$SCRIPT_DIR/demo/sdl_demo.c" \
    -L"$SCRIPT_DIR" -larctian_sdl2 -lm \
    -Wl,--gc-sections \
    -o "$OUT_DEMO"

UNSTRIPPED_SZ="$(stat -c%s "$OUT_DEMO")"
strip --strip-all "$OUT_DEMO" 2>/dev/null || true
STRIPPED_SZ="$(stat -c%s "$OUT_DEMO")"
LIB_SZ="$(stat -c%s "$OUT_LIB")"

echo "[SDL2] Sizes:"
echo "  libarctian_sdl2.a: ${LIB_SZ} bytes"
echo "  sdl_demo.elf:      ${STRIPPED_SZ} bytes (unstripped: ${UNSTRIPPED_SZ} bytes)"

echo "[SDL2] ELF verification ($OUT_DEMO):"
readelf -h "$OUT_DEMO" | grep -E 'Class:|Type:|Machine:'
INTERP_CNT="$(readelf -l "$OUT_DEMO" | grep -c 'INTERP' || true)"
NEEDED_CNT="$(readelf -d "$OUT_DEMO" | grep -c 'NEEDED' || true)"
TEXTREL_CNT="$(readelf -d "$OUT_DEMO" | grep -c 'TEXTREL' || true)"
echo "  PT_INTERP: ${INTERP_CNT}"
echo "  NEEDED:    ${NEEDED_CNT}"
echo "  TEXTREL:   ${TEXTREL_CNT}"

if [ "$INTERP_CNT" -ne 0 ] || [ "$NEEDED_CNT" -ne 0 ] || [ "$TEXTREL_CNT" -ne 0 ]; then
    echo "[SDL2] ERROR: ELF verification failed!" >&2
    exit 1
fi

echo "[SDL2] Build and verification succeeded."
