#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
OUT_ELF="$REPO_ROOT/build/userland/arctian-wayland.elf"

export PATH="$HOME/arctian-toolchain/host/bin:$PATH"
mkdir -p "$REPO_ROOT/build/userland"

echo "[Wayland] Compiling Arctian static-PIE ELF64 -> $OUT_ELF"
"$CC" -O2 -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror \
    -ffunction-sections -fdata-sections \
    -Wl,--gc-sections \
    "$SCRIPT_DIR/arctian_wayland.c" \
    -o "$OUT_ELF"

UNSTRIPPED_SZ="$(stat -c%s "$OUT_ELF")"
strip --strip-all "$OUT_ELF" 2>/dev/null || true
STRIPPED_SZ="$(stat -c%s "$OUT_ELF")"

echo "[Wayland] Binary size: ${STRIPPED_SZ} bytes (unstripped: ${UNSTRIPPED_SZ} bytes)"
echo "[Wayland] ELF verification ($OUT_ELF):"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:'
INTERP_CNT="$(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)"
NEEDED_CNT="$(readelf -d "$OUT_ELF" | grep -c 'NEEDED' || true)"
TEXTREL_CNT="$(readelf -d "$OUT_ELF" | grep -c 'TEXTREL' || true)"
echo "  PT_INTERP=${INTERP_CNT} NEEDED=${NEEDED_CNT} TEXTREL=${TEXTREL_CNT}"

if [ "$INTERP_CNT" -ne 0 ] || [ "$NEEDED_CNT" -ne 0 ] || [ "$TEXTREL_CNT" -ne 0 ]; then
    echo "[Wayland] ERROR: ELF verification failed!" >&2
    exit 1
fi

echo "[Wayland] Building WSL host self-test binaries..."
HOST_SRV="/tmp/arctian_wayland_host"
HOST_CLI="/tmp/test_wl_client"
SOCK_PATH="/tmp/test-wayland-0"

gcc -O2 -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror \
    -isystem "$REPO_ROOT/sdk/toolchain/include" \
    -isystem "$REPO_ROOT/include/arctian" \
    "$SCRIPT_DIR/arctian_wayland.c" -o "$HOST_SRV"

gcc -O2 -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror \
    "$SCRIPT_DIR/test_wl_client.c" -o "$HOST_CLI"

rm -f "$SOCK_PATH"
"$HOST_SRV" --headless-test --exit-on-disconnect --socket "$SOCK_PATH" &
SRV_PID=$!
trap 'kill "$SRV_PID" 2>/dev/null || true; rm -f "$SOCK_PATH"' EXIT

for _ in $(seq 1 50); do
    [ -S "$SOCK_PATH" ] && break
    sleep 0.05
done

if [ ! -S "$SOCK_PATH" ]; then
    echo "[Wayland] ERROR: Server socket $SOCK_PATH did not appear!" >&2
    exit 1
fi

echo "[Wayland] Running live wire-protocol test client..."
"$HOST_CLI" "$SOCK_PATH"
wait "$SRV_PID" || true
echo "[Wayland] All builds and tests passed."
