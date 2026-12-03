#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
OUT_DIR="$REPO_ROOT/build/userland"

export PATH="$HOME/arctian-toolchain/host/bin:$PATH"

mkdir -p "$OUT_DIR"

CFLAGS=(
    -O2
    -std=c11
    -D_GNU_SOURCE
    -Wall
    -Wextra
    -Werror
    -I"$SCRIPT_DIR"
    -Wl,--gc-sections
)

build_one() {
    local src="$1"
    local name="$2"
    local out="$OUT_DIR/$name"

    echo "[APPS] Compiling $src -> $out"
    "$CC" "${CFLAGS[@]}" "$SCRIPT_DIR/$src" -o "$out"
    strip --strip-all "$out" 2>/dev/null || true

    local sz
    sz="$(stat -c%s "$out")"
    local interp needed textrel
    interp="$(readelf -l "$out" | grep -c 'INTERP' || true)"
    needed="$(readelf -d "$out" | grep -c 'NEEDED' || true)"
    textrel="$(readelf -d "$out" | grep -c 'TEXTREL' || true)"

    echo "[APPS] $name: ${sz} bytes | PT_INTERP=${interp} | NEEDED=${needed} | TEXTREL=${textrel}"
    readelf -h "$out" | grep -E 'Class:|Type:|Machine:'

    if [ "$interp" -ne 0 ] || [ "$needed" -ne 0 ]; then
        echo "[APPS] ERROR: $name is not purely static!" >&2
        exit 1
    fi
}

build_one "metin_r3.c"       "metin_r3.elf"
build_one "taskmgr_r3.c"     "taskmgr_r3.elf"
build_one "terminal_r3.c"    "terminal_r3.elf"
build_one "calc_r3.c"        "calc_r3.elf"
build_one "filemanager_r3.c" "filemanager_r3.elf"
build_one "foto_r3.c"        "foto_r3.elf"
build_one "medya_r3.c"       "medya_r3.elf"
build_one "takvim_r3.c"      "takvim_r3.elf"

echo "[APPS] All Ring-3 desktop apps built cleanly."
