#!/usr/bin/env bash
# Build Firefox Ring-3 static-PIE self-extracting launcher (build/userland/firefox_launcher.elf),
# dynamic musl test binary (hello_dyn.elf), and self-contained single-file firefox.wlf
# (WLF1 + firefox.svg + launcher.elf + firefox_bundle.tar.gz + ARCFX1 trailer + ASG1 RSA-2048).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
CC="$REPO_ROOT/sdk/toolchain/arctian-cc"
TC="${ARCTIAN_TOOLCHAIN:-$HOME/arctian-toolchain}"
RUNTIME_DIR="${FIREFOX_RUNTIME_DIR:-/home/duck/firefox-runtime}"
BUNDLE_TAR="$RUNTIME_DIR/firefox_bundle.tar.gz"
OUT_ELF="$REPO_ROOT/build/userland/firefox_launcher.elf"
OUT_WLF="$REPO_ROOT/build/wlf/firefox.wlf"
RUNTIME_WLF="$RUNTIME_DIR/firefox.wlf"

export PATH="$TC/host/bin:$PATH"
mkdir -p "$REPO_ROOT/build/userland" "$REPO_ROOT/build/wlf" "$RUNTIME_DIR"

echo "=== [1/3] Compiling firefox_launcher.c -> build/userland/firefox_launcher.elf ==="
"$CC" \
    -O2 -std=c11 -D_GNU_SOURCE \
    -Wall -Wextra -Werror \
    -I"$REPO_ROOT/sdk/userland/apps" \
    -ffunction-sections -fdata-sections \
    -Wl,--gc-sections \
    "$SCRIPT_DIR/firefox_launcher.c" \
    -o "$OUT_ELF"

strip --strip-all "$OUT_ELF" 2>/dev/null || true

SZ="$(stat -c%s "$OUT_ELF")"
INTERP="$(readelf -l "$OUT_ELF" | grep -c 'INTERP' || true)"
NEEDED="$(readelf -d "$OUT_ELF" | grep -c 'NEEDED' || true)"
TEXTREL="$(readelf -d "$OUT_ELF" | grep -c 'TEXTREL' || true)"

echo "[firefox_launcher] ${SZ} bytes | PT_INTERP=${INTERP} | NEEDED=${NEEDED} | TEXTREL=${TEXTREL}"
readelf -h "$OUT_ELF" | grep -E 'Class:|Type:|Machine:'

if [ "$INTERP" -ne 0 ] || [ "$NEEDED" -ne 0 ] || [ "$TEXTREL" -ne 0 ]; then
    echo "ERROR: firefox_launcher.elf failed static-PIE verification!" >&2
    exit 1
fi

echo "=== [2/3] Compiling minimal dynamic musl test binary (hello_dyn.elf) ==="
source "$TC/env.sh"
SYS="$ARCTIAN_SYSROOT"
GLIB="$ARCTIAN_GCC_LIB"
CRT_START="$SYS/usr/lib/Scrt1.o"
[ -f "$CRT_START" ] || CRT_START="$SYS/usr/lib/crt1.o"

HELLO_OUT="$RUNTIME_DIR/hello_dyn.elf"
gcc -m64 -fPIE -fno-stack-protector \
    -nostdinc \
    -isystem "$GLIB/include" \
    -isystem "$SYS/usr/include" \
    -nostdlib -pie \
    -Wl,--dynamic-linker=/lib/ld-musl-x86_64.so.1 \
    -Wl,-z,noexecstack \
    "$CRT_START" "$SYS/usr/lib/crti.o" "$GLIB/crtbeginS.o" \
    "$SCRIPT_DIR/hello_dyn.c" \
    -L"$SYS/usr/lib" -L"$GLIB" \
    -lc -lgcc \
    "$GLIB/crtendS.o" "$SYS/usr/lib/crtn.o" \
    -o "$HELLO_OUT"

strip --strip-all "$HELLO_OUT" 2>/dev/null || true
if [ -d "$RUNTIME_DIR/rootfs/usr/bin" ]; then
    cp "$HELLO_OUT" "$RUNTIME_DIR/rootfs/usr/bin/hello_dyn.elf"
    chmod +x "$RUNTIME_DIR/rootfs/usr/bin/hello_dyn.elf"
fi
echo "[hello_dyn] $(stat -c%s "$HELLO_OUT") bytes"
readelf -l "$HELLO_OUT" | grep -E 'INTERP|interpreter' || true
readelf -d "$HELLO_OUT" | grep 'NEEDED' || true

echo "=== [3/3] Packing self-contained firefox.wlf ==="
if [ ! -f "$BUNDLE_TAR" ]; then
    echo "ERROR: $BUNDLE_TAR not found! Run sdk/firefox/fetch_alpine_firefox.sh first." >&2
    exit 1
fi

KEY_FILE="$REPO_ROOT/tools/keys/dev_rsa2048.txt"
if [ ! -f "$KEY_FILE" ] || [ ! -f "$REPO_ROOT/store/common/wlflib.py" ]; then
    echo "ERROR: dev_rsa2048.txt or wlflib.py not found!" >&2
    exit 1
fi

python3 - "$REPO_ROOT" "$OUT_ELF" "$SCRIPT_DIR/firefox.svg" "$BUNDLE_TAR" "$RUNTIME_WLF" "$OUT_WLF" "$KEY_FILE" <<'PY'
import os
import shutil
import struct
import sys

root, elf_path, icon_path, tar_path, runtime_wlf, out_wlf, key_path = sys.argv[1:8]
sys.path.insert(0, os.path.join(root, "store", "common"))
import wlflib

key = wlflib.load_key(key_path)
with open(elf_path, "rb") as f:
    elf_bytes = f.read()
with open(icon_path, "rb") as f:
    icon_bytes = f.read()
with open(tar_path, "rb") as f:
    tar_bytes = f.read()

assert tar_bytes[:2] == b"\x1f\x8b", "firefox_bundle.tar.gz is not valid gzip!"

meta = {
    "name": "firefox",
    "title": "Firefox",
    "version": "161.0.1",
    "publisher": "Mozilla / Arctian OS",
    "category": "Internet",
    "role": "ui",
    "handles": "html,htm,svg,pdf",
    "w": 1200,
    "h": 760,
    "resizable": True,
    "system": False,
    "permissions": ["fs", "net", "exec"],
}

# Compute exact payload_off inside the resulting WLF1 container
mblk = wlflib._pack_meta(meta)
payload_off = wlflib.HDR_SIZE + len(mblk) + len(icon_bytes)
tar_offset = payload_off + len(elf_bytes)
tar_size = len(tar_bytes)
trailer = struct.pack("<8sQQ", b"ARCFX1\x00\x00", tar_offset, tar_size)
assert len(trailer) == 24

combined_payload = elf_bytes + tar_bytes + trailer
assert len(combined_payload) + payload_off + wlflib.SIG_TRAILER_LEN <= wlflib.WLF_MAX_PACKAGE

print(f"[pack] launcher={len(elf_bytes)} B, bundle={tar_size} B ({tar_size/(1024*1024):.2f} MiB), tar_offset={tar_offset}")
blob = wlflib.pack_ring3_elf(meta, combined_payload, icon=icon_bytes, key=key, sign_pkg=True)

with open(runtime_wlf, "wb") as f:
    f.write(blob)
shutil.copy2(runtime_wlf, out_wlf)

# Full verification of WLF1, CRC, RSA-2048 signature, inner ELF64, and ARCFX1 trailer
info = wlflib.validate(blob)
sig_ok = wlflib.verify_pkg(blob, key)
assert info["flags"] & wlflib.WLF_FLAG_RING3_ELF
assert sig_ok, "RSA-2048 signature verification failed!"

inner_elf = blob[payload_off:payload_off + 64]
assert inner_elf[:4] == b"\x7fELF" and inner_elf[4] == 2, "Inner ELF64 header invalid!"
e_machine = struct.unpack_from("<H", inner_elf, 18)[0]
assert e_machine == 0x3E, f"Unexpected e_machine=0x{e_machine:x}"

assert blob[-260:-256] == b"ASG1", "Missing ASG1 signature trailer!"
tr_magic, tr_off, tr_sz = struct.unpack("<8sQQ", blob[-284:-260])
assert tr_magic == b"ARCFX1\x00\x00", f"Unexpected ARCFX1 magic: {tr_magic!r}"
assert tr_off == tar_offset and tr_sz == tar_size, "Trailer offset/size mismatch!"
assert blob[tr_off:tr_off + 2] == b"\x1f\x8b", "Embedded tar_offset does not point to gzip header!"

print(
    f"[firefox.wlf] OK: total={len(blob)} bytes ({len(blob)/(1024*1024):.2f} MiB) | "
    f"flags=0x{info['flags']:04x} | payload_off={payload_off} | "
    f"tar_off={tr_off} tar_sz={tr_sz} | RSA2048=OK | ARCFX1=OK"
)
PY

echo "=== Verifying with store/common/wlflib.py ==="
python3 "$REPO_ROOT/store/common/wlflib.py" "$RUNTIME_WLF"
