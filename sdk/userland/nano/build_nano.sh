#!/usr/bin/env bash
# Reproducible static-PIE x86-64 musl Ring-3 ELF64 build script for nano (kilo)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
OUT_DIR="$REPO_ROOT/build/userland"
OUT_ELF="${1:-$OUT_DIR/nano.elf}"

export PATH="$HOME/arctian-toolchain/host/bin:$PATH"

mkdir -p "$(dirname "$OUT_ELF")"

echo "[NANO] Compiling $SCRIPT_DIR/nano.c -> $OUT_ELF"
"$CC" -O2 -Wall -Wextra -Werror -Wl,--gc-sections "$SCRIPT_DIR/nano.c" -o "$OUT_ELF"
strip --strip-all "$OUT_ELF"

SZ="$(stat -c%s "$OUT_ELF")"
INTERP="$(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)"
NEEDED="$(readelf -d "$OUT_ELF" 2>/dev/null | grep -c 'NEEDED' || true)"
TEXTREL="$(readelf -d "$OUT_ELF" 2>/dev/null | grep -c 'TEXTREL' || true)"

echo "[NANO] nano.elf: ${SZ} bytes | PT_INTERP=${INTERP} | NEEDED=${NEEDED} | TEXTREL=${TEXTREL}"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:'

if [ "$INTERP" -ne 0 ] || [ "$NEEDED" -ne 0 ] || [ "$TEXTREL" -ne 0 ]; then
    echo "[NANO] ERROR: nano.elf is not a clean static-PIE ELF64!" >&2
    exit 1
fi
