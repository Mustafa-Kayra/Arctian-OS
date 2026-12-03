#!/usr/bin/env bash
# Pack Ring-3 ELF64 userland apps into self-contained Ring-3 .wlf executables
# in build/wlf/ using store/common/wlflib.py (WLF_FLAG_RING3_ELF + CRC + RSA-2048).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
OUT_DIR="$ROOT/build/wlf"
mkdir -p "$OUT_DIR"

python3 - "$ROOT" "$OUT_DIR" <<'PY'
import os
import struct
import sys

root = sys.argv[1]
out_dir = sys.argv[2]
sys.path.insert(0, os.path.join(root, "store", "common"))
import wlflib

key = wlflib.load_key(os.path.join(root, "tools", "keys", "dev_rsa2048.txt"))

SVG_TERMINAL = (
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48">'
    '<rect x="4" y="8" width="40" height="32" rx="5" fill="#181B22" stroke="#3B82F6" stroke-width="2"/>'
    '<path d="M13 19l7 5-7 5M23 29h11" fill="none" stroke="#E5E7EB" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"/>'
    '</svg>'
).encode("utf-8")

SVG_DOSYA = (
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48">'
    '<path d="M6 12a4 4 0 0 1 4-4h10l4 4h14a4 4 0 0 1 4 4v20a4 4 0 0 1-4 4H10a4 4 0 0 1-4-4V12z" '
    'fill="#181B22" stroke="#3B82F6" stroke-width="2"/>'
    '<path d="M6 18h36" stroke="#3B82F6" stroke-width="2"/>'
    '</svg>'
).encode("utf-8")

SVG_SISTEM = (
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48">'
    '<rect x="6" y="8" width="36" height="32" rx="4" fill="#181B22" stroke="#10B981" stroke-width="2"/>'
    '<path d="M10 26h6l4-10 6 16 4-8h8" fill="none" stroke="#10B981" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"/>'
    '</svg>'
).encode("utf-8")

SVG_CLI = (
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48">'
    '<rect x="6" y="8" width="36" height="32" rx="4" fill="#181B22" stroke="#F59E0B" stroke-width="2"/>'
    '<path d="M14 20l6 4-6 4M24 28h10" fill="none" stroke="#F59E0B" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"/>'
    '</svg>'
).encode("utf-8")

SVG_MEDYA = (
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48">'
    '<rect x="6" y="8" width="36" height="32" rx="5" fill="#181B22" stroke="#EC4899" stroke-width="2"/>'
    '<polygon points="19,16 33,24 19,32" fill="#EC4899"/>'
    '</svg>'
).encode("utf-8")

SVG_RAYCASTER = (
    '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 48">'
    '<rect x="6" y="8" width="36" height="32" rx="5" fill="#181B22" stroke="#8B5CF6" stroke-width="2"/>'
    '<path d="M12 16l12-4 12 4v16l-12 4-12-4z" fill="none" stroke="#8B5CF6" stroke-width="2"/>'
    '<path d="M24 12v24M12 16l12 6 12-6" fill="none" stroke="#A78BFA" stroke-width="1.8"/>'
    '</svg>'
).encode("utf-8")

APPS = [
    {
        "out": "terminal.wlf",
        "elf": "build/userland/terminal_r3.elf",
        "icon_svg": SVG_TERMINAL,
        "meta": {
            "name": "terminal",
            "title": "Terminal",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Araclar",
            "role": "ui",
            "w": 780,
            "h": 470,
            "resizable": True,
            "system": True,
            "permissions": ["fs", "exec"],
        },
    },
    {
        "out": "dosya.wlf",
        "elf": "build/userland/filemanager_r3.elf",
        "icon_svg": SVG_DOSYA,
        "meta": {
            "name": "dosya",
            "title": "Dosya Yoneticisi",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Araclar",
            "role": "ui",
            "w": 1080,
            "h": 600,
            "resizable": True,
            "system": True,
            "permissions": ["fs", "exec"],
        },
    },
    {
        "out": "metin.wlf",
        "elf": "build/userland/metin_r3.elf",
        "icon_path": "desktop/apps/metin/icon.svg",
        "meta": {
            "name": "metin",
            "title": "Metin Duzenleyici",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Araclar",
            "role": "ui",
            "handles": "md,txt,json,cfg,ini,log",
            "w": 880,
            "h": 560,
            "resizable": True,
            "system": True,
            "permissions": ["fs"],
        },
    },
    {
        "out": "sistem.wlf",
        "elf": "build/userland/taskmgr_r3.elf",
        "icon_svg": SVG_SISTEM,
        "meta": {
            "name": "sistem",
            "title": "Sistem Izleyici",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Sistem",
            "role": "ui",
            "w": 880,
            "h": 560,
            "resizable": True,
            "system": True,
            "permissions": ["fs"],
        },
    },
    {
        "out": "foto.wlf",
        "elf": "build/userland/foto_r3.elf",
        "icon_path": "desktop/apps/foto/icon.svg",
        "meta": {
            "name": "foto",
            "title": "Fotograflar",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Medya",
            "role": "ui",
            "handles": "png,jpg,jpeg,bmp,gif,tga,ppm",
            "w": 880,
            "h": 560,
            "resizable": True,
            "system": True,
            "permissions": ["fs"],
        },
    },
    {
        "out": "takvim.wlf",
        "elf": "build/userland/takvim_r3.elf",
        "icon_path": "desktop/apps/takvim/icon.svg",
        "meta": {
            "name": "takvim",
            "title": "Takvim",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Araclar",
            "role": "ui",
            "w": 880,
            "h": 560,
            "resizable": True,
            "system": True,
            "permissions": ["fs"],
        },
    },
    {
        "out": "hesap.wlf",
        "elf": "build/userland/calc_r3.elf",
        "icon_path": "desktop/apps/hesap/icon.svg",
        "meta": {
            "name": "hesap",
            "title": "Hesap Makinesi",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Araclar",
            "role": "ui",
            "w": 430,
            "h": 580,
            "system": True,
            "permissions": [],
        },
    },
    {
        "out": "doom.wlf",
        "elf": "build/doom.stripped.elf",
        "icon_path": "sdk/doom/wlf_launcher/icon.svg",
        "meta": {
            "name": "doom",
            "title": "DOOM",
            "version": "1.0",
            "publisher": "Arctian SDK",
            "category": "Oyun",
            "role": "ui",
            "w": 640,
            "h": 400,
            "permissions": ["fs", "exec"],
        },
    },
    {
        "out": "busybox.wlf",
        "elf": "build/userland/busybox.elf",
        "icon_svg": SVG_CLI,
        "meta": {
            "name": "busybox",
            "title": "BusyBox",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Araclar",
            "role": "cli",
            "entry": "busybox",
            "w": 720,
            "h": 440,
            "system": True,
            "permissions": ["fs", "exec"],
        },
    },
    {
        "out": "tcc.wlf",
        "elf": "build/userland/tcc.elf",
        "icon_svg": SVG_CLI,
        "meta": {
            "name": "tcc",
            "title": "Tiny C Compiler",
            "version": "0.9.27",
            "publisher": "Arctian OS",
            "category": "Gelistirme",
            "role": "cli",
            "entry": "tcc",
            "handles": "c",
            "w": 720,
            "h": 440,
            "system": True,
            "permissions": ["fs", "exec"],
        },
    },
    {
        "out": "medya.wlf",
        "elf": "build/userland/medya_r3.elf",
        "icon_svg": SVG_MEDYA,
        "meta": {
            "name": "medya",
            "title": "Medya Oynatıcı",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Medya",
            "role": "ui",
            "handles": "mp3,wav",
            "w": 780,
            "h": 480,
            "resizable": True,
            "system": True,
            "permissions": ["fs"],
        },
    },
    {
        "out": "python.wlf",
        "elf": "build/userland/python.elf",
        "icon_svg": SVG_CLI,
        "meta": {
            "name": "python",
            "title": "Python",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Gelistirme",
            "role": "cli",
            "entry": "python",
            "handles": "py",
            "w": 720,
            "h": 440,
            "system": True,
            "permissions": ["fs", "exec"],
        },
    },
    {
        "out": "lua.wlf",
        "elf": "build/userland/lua.elf",
        "icon_svg": SVG_CLI,
        "meta": {
            "name": "lua",
            "title": "Lua",
            "version": "5.4.7",
            "publisher": "Arctian OS",
            "category": "Gelistirme",
            "role": "cli",
            "entry": "lua",
            "handles": "lua",
            "w": 720,
            "h": 440,
            "system": True,
            "permissions": ["fs", "exec"],
        },
    },
    {
        "out": "sqlite3.wlf",
        "elf": "build/userland/sqlite3.elf",
        "icon_svg": SVG_CLI,
        "meta": {
            "name": "sqlite3",
            "title": "SQLite 3",
            "version": "3.54.1",
            "publisher": "Arctian OS",
            "category": "Gelistirme",
            "role": "cli",
            "entry": "sqlite3",
            "handles": "db,sqlite,sqlite3,sql",
            "w": 720,
            "h": 440,
            "system": True,
            "permissions": ["fs"],
        },
    },
    {
        "out": "make.wlf",
        "elf": "build/userland/make.elf",
        "icon_svg": SVG_CLI,
        "meta": {
            "name": "make",
            "title": "GNU Make",
            "version": "4.4.1",
            "publisher": "Arctian OS",
            "category": "Gelistirme",
            "role": "cli",
            "entry": "make",
            "w": 720,
            "h": 440,
            "system": True,
            "permissions": ["fs", "exec"],
        },
    },
    {
        "out": "nano.wlf",
        "elf": "build/userland/nano.elf",
        "icon_svg": SVG_CLI,
        "meta": {
            "name": "nano",
            "title": "Nano",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Araclar",
            "role": "cli",
            "entry": "nano",
            "handles": "txt,c,h,py,lua,sh,md",
            "w": 720,
            "h": 440,
            "system": True,
            "permissions": ["fs"],
        },
    },
    {
        "out": "fetch.wlf",
        "elf": "build/userland/fetch.elf",
        "icon_svg": SVG_CLI,
        "meta": {
            "name": "fetch",
            "title": "Fetch",
            "version": "1.0",
            "publisher": "Arctian OS",
            "category": "Araclar",
            "role": "cli",
            "entry": "fetch",
            "w": 720,
            "h": 440,
            "system": True,
            "permissions": ["fs", "net"],
        },
    },
    {
        "out": "raycaster.wlf",
        "elf": "build/userland/sdl_demo.elf",
        "icon_svg": SVG_RAYCASTER,
        "meta": {
            "name": "raycaster",
            "title": "3D Raycaster",
            "version": "1.0",
            "publisher": "Arctian SDK",
            "category": "Oyunlar",
            "role": "ui",
            "w": 640,
            "h": 400,
            "resizable": True,
            "system": False,
            "permissions": ["fs"],
        },
    },
]

for spec in APPS:
    elf_path = os.path.join(root, spec["elf"])
    if not os.path.isfile(elf_path):
        raise SystemExit("Eksik Ring-3 ELF64: %s" % elf_path)
    with open(elf_path, "rb") as f:
        elf_bytes = f.read()

    if "icon_path" in spec:
        with open(os.path.join(root, spec["icon_path"]), "rb") as f:
            icon = f.read()
    else:
        icon = spec["icon_svg"]

    blob = wlflib.pack_ring3_elf(spec["meta"], elf_bytes, icon=icon, key=key, sign_pkg=True)
    out_path = os.path.join(out_dir, spec["out"])
    with open(out_path, "wb") as f:
        f.write(blob)

    info = wlflib.validate(blob)
    sig_ok = wlflib.verify_pkg(blob, key)
    hdr = struct.unpack_from(wlflib.HDR_FMT, blob, 0)
    poff, plen = hdr[11], hdr[12]
    assert info["flags"] & wlflib.WLF_FLAG_RING3_ELF, "missing WLF_FLAG_RING3_ELF"
    assert bool(info["flags"] & wlflib.WLF_FLAG_SYSTEM) == bool(spec["meta"].get("system")), "WLF_FLAG_SYSTEM mismatch"
    assert blob[poff:poff + 4] == b"\x7fELF", "payload is not ELF"
    assert sig_ok, "invalid RSA signature"

    print("%-14s %7d B  (ELF %7d B, flags=0x%04x, role=%d, sig=%s)" % (
        spec["out"], len(blob), plen, info["flags"], info["role"], "OK" if sig_ok else "FAIL"
    ))
PY
