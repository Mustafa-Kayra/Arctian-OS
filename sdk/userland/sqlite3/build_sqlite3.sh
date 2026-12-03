#!/usr/bin/env bash
# Reproducible static-PIE x86-64 musl Ring-3 ELF64 build script for SQLite 3 CLI
# Output: build/userland/sqlite3.elf
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
TC="${ARCTIAN_TOOLCHAIN:-$HOME/arctian-toolchain}"

OUT_ELF="${1:-$REPO_ROOT/build/userland/sqlite3.elf}"
BUILD_ROOT="${SQLITE_BUILD_DIR:-/tmp/sqlite_build}"
SQLITE_YEAR="${SQLITE_YEAR:-2026}"
SQLITE_VER="${SQLITE_VER:-3540100}"
SQLITE_ZIP="sqlite-amalgamation-${SQLITE_VER}.zip"
SQLITE_URL="https://www.sqlite.org/${SQLITE_YEAR}/${SQLITE_ZIP}"
SQLITE_SRC="$BUILD_ROOT/sqlite-amalgamation-${SQLITE_VER}"

if [ ! -f "$TC/env.sh" ]; then
    echo "[SQLite3] Arctian musl toolchain missing, running sdk/toolchain/build-toolchain.sh..."
    bash "$REPO_ROOT/sdk/toolchain/build-toolchain.sh"
fi

for tool in curl python3 strip readelf; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "[SQLite3] ERROR: missing host tool '$tool'" >&2
        exit 1
    fi
done

mkdir -p "$BUILD_ROOT" "$(dirname "$OUT_ELF")"

if [ ! -f "$BUILD_ROOT/$SQLITE_ZIP" ]; then
    echo "[SQLite3] Downloading $SQLITE_URL..."
    curl -fsSL --retry 3 "$SQLITE_URL" -o "$BUILD_ROOT/$SQLITE_ZIP"
fi

if [ ! -f "$SQLITE_SRC/sqlite3.c" ] || [ ! -f "$SQLITE_SRC/shell.c" ] || [ ! -f "$SQLITE_SRC/sqlite3.h" ]; then
    echo "[SQLite3] Extracting $SQLITE_ZIP -> $BUILD_ROOT..."
    python3 -m zipfile -e "$BUILD_ROOT/$SQLITE_ZIP" "$BUILD_ROOT"
fi

echo "[SQLite3] Compiling static-PIE sqlite3.elf..."
CFLAGS_SQLITE=(
    -O2
    -DSQLITE_THREADSAFE=0
    -DSQLITE_OMIT_LOAD_EXTENSION
    -DSQLITE_TEMP_STORE=2
    -I"$SQLITE_SRC"
)

# Compile object files separately first, then link into static-PIE ELF
"$CC" "${CFLAGS_SQLITE[@]}" -c "$SQLITE_SRC/sqlite3.c" -o "$BUILD_ROOT/sqlite3.o"
"$CC" "${CFLAGS_SQLITE[@]}" -c "$SQLITE_SRC/shell.c"   -o "$BUILD_ROOT/shell.o"
"$CC" "$BUILD_ROOT/shell.o" "$BUILD_ROOT/sqlite3.o" -lm -o "$OUT_ELF"

echo "[SQLite3] Stripping -> $OUT_ELF..."
strip --strip-all "$OUT_ELF"

echo "[SQLite3] Binary size:"
ls -lh "$OUT_ELF"
stat -c "Exact bytes: %s" "$OUT_ELF"

echo "[SQLite3] ELF verification:"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:|Entry point'
PT_INTERP_CNT=$(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)
NEEDED_CNT=$(readelf -d "$OUT_ELF" | grep -c 'NEEDED' || true)
TEXTREL_CNT=$(readelf -d "$OUT_ELF" | grep -c 'TEXTREL' || true)
echo "PT_INTERP: $PT_INTERP_CNT"
echo "NEEDED:    $NEEDED_CNT"
echo "TEXTREL:   $TEXTREL_CNT"
if [ "$PT_INTERP_CNT" -ne 0 ] || [ "$NEEDED_CNT" -ne 0 ] || [ "$TEXTREL_CNT" -ne 0 ]; then
    echo "[SQLite3] ERROR: ELF is not clean static-PIE!" >&2
    exit 1
fi

echo "[SQLite3] Smoke tests:"
"$OUT_ELF" --version
OUT_TEST="$("$OUT_ELF" :memory: "CREATE TABLE t(x); INSERT INTO t VALUES(42); SELECT 'sql-ok', x FROM t;")"
echo "$OUT_TEST"
[ "$OUT_TEST" = "sql-ok|42" ]
echo "[SQLite3] All checks PASSED!"
