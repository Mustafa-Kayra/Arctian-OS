#!/usr/bin/env python3
"""desktop/apps/*/app.json -> apps_registry.c üreticisi.

Hem legacy kernel build'i hem de Linux host portu (linux/desktop-host)
bu üreticiyi kullanır. ARCTIAN_OBJ ortam değişkeni çıktı dizinini verir
($ARCTIAN_OBJ/desktop/apps_registry.c); verilmezse build/desktop/.

Her uygulama -Dapp_entry=app_<dizin>_entry ile derlenir; registry bu
giriş noktalarına referans verir. İkon: "icon" alanındaki dosya yoksa
dizindeki icon.svg/icon.png kullanılır; SVG C string olarak, PNG byte
dizisi olarak gömülür.
"""
import json
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
APPS_DIR = ROOT / "desktop" / "apps"


def c_str(data: bytes) -> str:
    out = []
    for b in data:
        c = chr(b)
        if c == '"':
            out.append('\\"')
        elif c == "\\":
            out.append("\\\\")
        elif c == "\n":
            out.append("\\n")
        elif c == "\t":
            out.append("\\t")
        elif c == "\r":
            out.append("\\r")
        elif 32 <= b < 127:
            out.append(c)
        else:
            out.append(f"\\x{b:02x}")
    # Satırları böl (C derleyicisi bitişik string literallerini birleştirir).
    lines = []
    cur = []
    for tok in out:
        cur.append(tok)
        if len(cur) >= 120:
            lines.append('"' + "".join(cur) + '"')
            cur = []
    if cur:
        lines.append('"' + "".join(cur) + '"')
    return "\n".join(lines) or '""'


def c_bytes(data: bytes) -> str:
    lines = []
    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        lines.append("\t" + ",".join(f"0x{b:02x}" for b in chunk) + ",")
    return "\n".join(lines)


def main() -> int:
    out_dir = Path(os.environ.get("ARCTIAN_OBJ") or ROOT / "build" / "desktop")
    target = out_dir / "desktop" / "apps_registry.c"

    apps = []
    for d in sorted(p for p in APPS_DIR.iterdir() if p.is_dir()):
        aj = d / "app.json"
        if not aj.exists():
            continue
        meta = json.loads(aj.read_text(encoding="utf-8"))
        name = meta["name"]
        icon_field = meta.get("icon", "")
        icon_path = d / icon_field if icon_field else d / "icon.svg"
        if not icon_path.exists():
            for cand in ("icon.svg", "icon.png"):
                if (d / cand).exists():
                    icon_path = d / cand
                    break
        icon_svg_c = icon_png_c = "0"
        if icon_path.suffix == ".svg" and icon_path.exists():
            icon_svg_c = f"icon_svg_{name}"
        elif icon_path.exists():
            icon_png_c = f"icon_png_{name}"
        apps.append({
            "dir": d.name, "name": name, "title": meta.get("title", name),
            "category": meta.get("category", "Genel"),
            "handles": meta.get("handles", ""),
            "w": int(meta.get("w", 0)), "h": int(meta.get("h", 0)),
            "icon_path": icon_path if icon_path.exists() else None,
            "icon_svg_c": icon_svg_c, "icon_png_c": icon_png_c,
        })

    if not apps:
        print("gen_apps: uygulama yok", file=sys.stderr)
        return 1

    parts = [
        "/* Otomatik üretilir: tools/gen_apps.py — elle düzenlemeyin. */",
        '#include "app.h"',
        '#include "lvgl.h"',
        '#include "asi.h"',
        "",
    ]

    protos = []
    icons = []
    for a in apps:
        protos.append(f"void app_{a['dir']}_entry(lv_obj_t *win, asi_t *asi);")
        if a["icon_path"] and a["icon_path"].suffix == ".svg":
            svg = a["icon_path"].read_bytes()
            icons.append(f"static const char {a['icon_svg_c']}[] =\n{c_str(svg)};\n")
        elif a["icon_path"]:
            png = a["icon_path"].read_bytes()
            icons.append(
                f"static const unsigned char {a['icon_png_c']}[] = {{\n{c_bytes(png)}\n}};\n"
                f"static const unsigned int {a['icon_png_c']}_len = {len(png)};\n")

    parts.append("\n".join(protos))
    parts.append("\n" + "\n".join(icons))

    entries = []
    for a in apps:
        handles = json.dumps(a["handles"], ensure_ascii=False) if a["handles"] else '""'
        fields = [
            f'.name = "{a["name"]}"',
            f'.title = {json.dumps(a["title"], ensure_ascii=False)}',
            f'.category = {json.dumps(a["category"], ensure_ascii=False)}',
            f'.handles = {handles}',
            f'.icon_svg = {a["icon_svg_c"] if a["icon_svg_c"] != "0" else "0"}',
            f'.entry = app_{a["dir"]}_entry',
            f'.win_w = {a["w"]}',
            f'.win_h = {a["h"]}',
            f'.flags = 0',
            f'.icon_png = {a["icon_png_c"] if a["icon_png_c"] != "0" else "0"}',
            f'.icon_png_len = {a["icon_png_c"] + "_len" if a["icon_png_c"] != "0" else "0"}',
        ]
        entries.append("\t{\n\t\t" + ",\n\t\t".join(fields) + "\n\t},")

    parts.append("const arctian_app_t arctian_apps[] = {\n" + "\n".join(entries) + "\n};")
    parts.append(f"const int arctian_app_count = (int)(sizeof(arctian_apps) / sizeof(arctian_apps[0]));\n")

    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text("\n".join(parts), encoding="utf-8")
    print(f"apps_registry üretildi: {target} ({len(apps)} uygulama)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
