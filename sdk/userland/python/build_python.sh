#!/usr/bin/env bash
# Reproducible static-PIE x86-64 musl Ring-3 ELF64 build script for MicroPython (ports/unix)
# Output: build/userland/python.elf
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
TC="${ARCTIAN_TOOLCHAIN:-$HOME/arctian-toolchain}"

OUT_ELF="${1:-$REPO_ROOT/build/userland/python.elf}"
BUILD_ROOT="${PYTHON_BUILD_DIR:-/tmp/micropython_build}"
MP_REPO="${MICROPYTHON_REPO:-https://github.com/micropython/micropython.git}"
MP_SRC="$BUILD_ROOT/micropython"

if [ ! -f "$TC/env.sh" ]; then
    echo "[Python] Arctian musl toolchain missing, running sdk/toolchain/build-toolchain.sh..."
    bash "$REPO_ROOT/sdk/toolchain/build-toolchain.sh"
fi

for tool in git make python3 strip readelf; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "[Python] ERROR: missing host tool '$tool'" >&2
        exit 1
    fi
done

mkdir -p "$BUILD_ROOT" "$(dirname "$OUT_ELF")"

if [ ! -d "$MP_SRC/.git" ]; then
    echo "[Python] Cloning MicroPython into $MP_SRC..."
    rm -rf "$MP_SRC"
    git clone --depth 1 "$MP_REPO" "$MP_SRC"
fi

MAKE_ARGS=(
    -C "$MP_SRC/ports/unix"
    -j4
    VARIANT=standard
    CC="$CC"
    LD="$CC"
    MICROPY_PY_BTREE=0
    MICROPY_PY_FFI=0
    MICROPY_PY_TERMIOS=0
    MICROPY_PY_SOCKET=1
    MICROPY_PY_SSL=0
    MICROPY_PY_THREAD=0
    MICROPY_USE_READLINE=1
    FROZEN_MANIFEST=
)

echo "[Python] Cleaning previous build..."
make "${MAKE_ARGS[@]}" clean >/dev/null 2>&1 || true

echo "[Python] Building MicroPython (ports/unix, standard variant, static-PIE)..."
make "${MAKE_ARGS[@]}"

echo "[Python] Installing & stripping -> $OUT_ELF..."
cp -f "$MP_SRC/ports/unix/build-standard/micropython" "$OUT_ELF"
strip --strip-all "$OUT_ELF"

echo "[Python] Binary size:"
ls -lh "$OUT_ELF"
stat -c "Exact bytes: %s" "$OUT_ELF"

echo "[Python] ELF verification:"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:|Entry point'
PT_INTERP_CNT=$(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)
NEEDED_CNT=$(readelf -d "$OUT_ELF" | grep -c 'NEEDED' || true)
TEXTREL_CNT=$(readelf -d "$OUT_ELF" | grep -c 'TEXTREL' || true)
echo "PT_INTERP: $PT_INTERP_CNT"
echo "NEEDED:    $NEEDED_CNT"
echo "TEXTREL:   $TEXTREL_CNT"
if [ "$PT_INTERP_CNT" -ne 0 ] || [ "$NEEDED_CNT" -ne 0 ] || [ "$TEXTREL_CNT" -ne 0 ]; then
    echo "[Python] ERROR: ELF is not clean static-PIE!" >&2
    exit 1
fi

echo "[Python] Smoke tests:"
"$OUT_ELF" --version
OUT_CMD="$("$OUT_ELF" -c "print('py-ok', sum(range(10)))")"
echo "$OUT_CMD"
[ "$OUT_CMD" = "py-ok 45" ]

OUT_PIPE="$(echo "print(2**10)" | "$OUT_ELF")"
echo "$OUT_PIPE"
[ "$OUT_PIPE" = "1024" ]
echo "[Python] All checks PASSED!"
