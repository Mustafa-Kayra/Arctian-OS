#!/usr/bin/env python3
"""Arctian OS GRUB splash üretici.

Wallpaper (design/wallpaper/back.png) üzerine logo (design/logo/logo.png)
ve başlık yerleştirir; çıktı GRUB tema dizinine yazılır.

Kullanım: scripts/gen-grub-splash.py [çıkış.png]
"""
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else \
    ROOT / "debian/config/includes.binary/boot/grub/splash.png"

W, H = 1024, 576


def main() -> None:
    wall = Image.open(ROOT / "design/wallpaper/back.png").convert("RGB")
    # 16:9'a merkez kırpmasıyla ölçekle
    scale = max(W / wall.width, H / wall.height)
    wall = wall.resize((round(wall.width * scale), round(wall.height * scale)))
    x = (wall.width - W) // 2
    y = (wall.height - H) // 2
    img = wall.crop((x, y, x + W, y + H))

    # Okunabilirlik için karartma
    dark = Image.new("RGB", (W, H), (8, 12, 18))
    img = Image.blend(img, dark, 0.45)

    # Logo (merkezde)
    logo = Image.open(ROOT / "design/logo/logo.png").convert("RGBA")
    logo_h = 190
    logo = logo.resize((logo_h, logo_h), Image.LANCZOS)
    img.paste(logo, ((W - logo_h) // 2, 60), logo)

    # Başlık
    draw = ImageDraw.Draw(img)
    font = ImageFont.truetype(str(ROOT / "design/font/Anton.ttf"), 56)
    title = "ARCTIAN OS"
    tw = draw.textlength(title, font=font)
    draw.text(((W - tw) // 2, 60 + logo_h + 18), title, font=font, fill=(232, 236, 242))

    OUT.parent.mkdir(parents=True, exist_ok=True)
    img.save(OUT, "PNG")
    print(f"GRUB splash yazıldı: {OUT} ({OUT.stat().st_size} bayt)")


if __name__ == "__main__":
    main()
