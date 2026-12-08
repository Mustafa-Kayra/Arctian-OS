#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
OUT_LIB="$SCRIPT_DIR/libarctian_gl.a"
OBJ_FILE="$SCRIPT_DIR/arctian_gl.o"
OUT_DEMO="$REPO_ROOT/build/userland/gl_cube.elf"
OUT_WLF="$REPO_ROOT/build/wlf/gl_cube.wlf"

export PATH="$HOME/arctian-toolchain/host/bin:$PATH"

mkdir -p "$REPO_ROOT/build/userland" "$REPO_ROOT/build/wlf"

echo "[GL] Compiling arctian_gl.c..."
"$CC" -O2 -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror \
    -ffunction-sections -fdata-sections \
    -I"$SCRIPT_DIR/include" \
    -c "$SCRIPT_DIR/src/arctian_gl.c" \
    -o "$OBJ_FILE"

echo "[GL] Archiving $OUT_LIB..."
rm -f "$OUT_LIB"
ar rcs "$OUT_LIB" "$OBJ_FILE"
rm -f "$OBJ_FILE"

echo "[GL] Building showcase app -> $OUT_DEMO..."
"$CC" -O2 -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror \
    -ffunction-sections -fdata-sections \
    -I"$SCRIPT_DIR/include" \
    "$SCRIPT_DIR/demo/gl_cube.c" \
    -L"$SCRIPT_DIR" -larctian_gl -lm \
    -Wl,--gc-sections \
    -o "$OUT_DEMO"

UNSTRIPPED_SZ="$(stat -c%s "$OUT_DEMO")"
strip --strip-all "$OUT_DEMO" 2>/dev/null || true
STRIPPED_SZ="$(stat -c%s "$OUT_DEMO")"
LIB_SZ="$(stat -c%s "$OUT_LIB")"

echo "[GL] Sizes:"
echo "  libarctian_gl.a: ${LIB_SZ} bytes"
echo "  gl_cube.elf:     ${STRIPPED_SZ} bytes (unstripped: ${UNSTRIPPED_SZ} bytes)"

echo "[GL] ELF verification ($OUT_DEMO):"
readelf -h "$OUT_DEMO" | grep -E 'Class:|Type:|Machine:'
INTERP_CNT="$(readelf -l "$OUT_DEMO" | grep -c 'INTERP' || true)"
NEEDED_CNT="$(readelf -d "$OUT_DEMO" | grep -c 'NEEDED' || true)"
TEXTREL_CNT="$(readelf -d "$OUT_DEMO" | grep -c 'TEXTREL' || true)"
echo "  PT_INTERP: ${INTERP_CNT}"
echo "  NEEDED:    ${NEEDED_CNT}"
echo "  TEXTREL:   ${TEXTREL_CNT}"

if [ "$INTERP_CNT" -ne 0 ] || [ "$NEEDED_CNT" -ne 0 ] || [ "$TEXTREL_CNT" -ne 0 ]; then
    echo "[GL] ERROR: ELF verification failed!" >&2
    exit 1
fi

echo "[GL] Packing Ring-3 WLF -> $OUT_WLF..."
python3 - "$REPO_ROOT" "$OUT_DEMO" "$OUT_WLF" <<'PY'
import os
import struct
import sys

root, elf_path, wlf_path = sys.argv[1], sys.argv[2], sys.argv[3]
sys.path.insert(0, os.path.join(root, "store", "common"))
import wlflib

key = wlflib.load_key(os.path.join(root, "tools", "keys", "dev_rsa2048.txt"))
with open(elf_path, "rb") as f:
    elf_bytes = f.read()

SVG_GL_CUBE = (
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48">'
    '<rect x="4" y="4" width="40" height="40" rx="8" fill="#0F172A" stroke="#38BDF8" stroke-width="2"/>'
    '<polygon points="24,10 37,17 24,24 11,17" fill="#38BDF8" fill-opacity="0.85"/>'
    '<polygon points="11,17 24,24 24,38 11,31" fill="#0284C7" fill-opacity="0.9"/>'
    '<polygon points="37,17 37,31 24,38 24,24" fill="#0EA5E9" fill-opacity="0.75"/>'
    '<path d="M24 10l13 7v14l-13 7-13-7V17zM11 17l13 7 13-7M24 24v14" fill="none" stroke="#E0F2FE" stroke-width="1.6" stroke-linejoin="round"/>'
    '</svg>'
).encode("utf-8")

meta = {
    "name": "gl_cube",
    "title": "OpenGL 3D Cube",
    "version": "1.0",
    "publisher": "Arctian SDK",
    "category": "Geliştirici",
    "role": "ui",
    "w": 720,
    "h": 520,
    "resizable": True,
    "system": False,
    "permissions": ["fs"],
}

blob = wlflib.pack_ring3_elf(meta, elf_bytes, icon=SVG_GL_CUBE, key=key, sign_pkg=True)
with open(wlf_path, "wb") as f:
    f.write(blob)

info = wlflib.validate(blob)
sig_ok = wlflib.verify_pkg(blob, key)
hdr = struct.unpack_from(wlflib.HDR_FMT, blob, 0)
poff, plen = hdr[11], hdr[12]
assert info["flags"] & wlflib.WLF_FLAG_RING3_ELF
assert not (info["flags"] & wlflib.WLF_FLAG_SYSTEM)
assert blob[poff:poff + 4] == b"\x7fELF"
assert sig_ok

print("  gl_cube.wlf: %d B (ELF %d B, cat=%s, flags=0x%04x, sig=%s)" % (
    len(blob), plen, info["category"], info["flags"], "OK" if sig_ok else "FAIL"
))
PY

echo "[GL] Running WSL headless rasterizer test..."
"$OUT_DEMO" --headless-test

echo "[GL] Build and verification succeeded."
