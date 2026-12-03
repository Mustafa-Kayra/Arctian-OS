#!/usr/bin/env bash
# Reproducible static-PIE x86-64 musl Ring-3 ELF64 build script for Lua 5.4.7
# Output: build/userland/lua.elf
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
TC="${ARCTIAN_TOOLCHAIN:-$HOME/arctian-toolchain}"

OUT_ELF="${1:-$REPO_ROOT/build/userland/lua.elf}"
BUILD_ROOT="${LUA_BUILD_DIR:-/tmp/lua_build}"
LUA_VER="5.4.7"
LUA_TARBALL="lua-${LUA_VER}.tar.gz"
LUA_URL="https://www.lua.org/ftp/${LUA_TARBALL}"
LUA_SRC="$BUILD_ROOT/lua-${LUA_VER}"

if [ ! -f "$TC/env.sh" ]; then
    echo "[Lua] Arctian musl toolchain missing, running sdk/toolchain/build-toolchain.sh..."
    bash "$REPO_ROOT/sdk/toolchain/build-toolchain.sh"
fi

for tool in curl tar make strip readelf; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "[Lua] ERROR: missing host tool '$tool'" >&2
        exit 1
    fi
done

mkdir -p "$BUILD_ROOT" "$(dirname "$OUT_ELF")"

if [ ! -f "$BUILD_ROOT/$LUA_TARBALL" ]; then
    echo "[Lua] Downloading $LUA_URL..."
    curl -fsSL --retry 3 "$LUA_URL" -o "$BUILD_ROOT/$LUA_TARBALL"
fi

if [ ! -d "$LUA_SRC/src" ]; then
    echo "[Lua] Extracting $LUA_TARBALL -> $BUILD_ROOT..."
    tar -xzf "$BUILD_ROOT/$LUA_TARBALL" -C "$BUILD_ROOT"
fi

echo "[Lua] Cleaning previous build..."
make -C "$LUA_SRC/src" clean >/dev/null 2>&1 || true

echo "[Lua] Building Lua $LUA_VER (static-PIE, POSIX without -ldl/readline)..."
make -C "$LUA_SRC/src" -j4 posix \
    CC="$CC -std=gnu99" \
    MYCFLAGS="-O2 -DLUA_USE_POSIX" \
    MYLDFLAGS="" \
    MYLIBS=""

echo "[Lua] Installing & stripping -> $OUT_ELF..."
cp -f "$LUA_SRC/src/lua" "$OUT_ELF"
strip --strip-all "$OUT_ELF"

echo "[Lua] Binary size:"
ls -lh "$OUT_ELF"
stat -c "Exact bytes: %s" "$OUT_ELF"

echo "[Lua] ELF verification:"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:|Entry point'
PT_INTERP_CNT=$(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)
NEEDED_CNT=$(readelf -d "$OUT_ELF" | grep -c 'NEEDED' || true)
TEXTREL_CNT=$(readelf -d "$OUT_ELF" | grep -c 'TEXTREL' || true)
echo "PT_INTERP: $PT_INTERP_CNT"
echo "NEEDED:    $NEEDED_CNT"
echo "TEXTREL:   $TEXTREL_CNT"
if [ "$PT_INTERP_CNT" -ne 0 ] || [ "$NEEDED_CNT" -ne 0 ] || [ "$TEXTREL_CNT" -ne 0 ]; then
    echo "[Lua] ERROR: ELF is not clean static-PIE!" >&2
    exit 1
fi

echo "[Lua] Smoke tests:"
"$OUT_ELF" -v
OUT_TEST="$("$OUT_ELF" -e "print('lua-ok', 6*7)")"
echo "$OUT_TEST"
[ "$OUT_TEST" = $'lua-ok\t42' ]
echo "[Lua] All checks PASSED!"
