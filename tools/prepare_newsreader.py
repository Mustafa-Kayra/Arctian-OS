#!/usr/bin/env python3
"""Optional maintainer tool; the native/host builds use checked-in subsets.

Usage: python3 tools/prepare_newsreader.py /path/to/Newsreader[opsz,wght].ttf
Reference: docs/ai/TYPOGRAPHY.md. Reproduced with fontTools 4.61.1.
"""
import hashlib
from pathlib import Path
import sys

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

SOURCE = "8a08d13f8a6c0d51be379a60af84f945f65369a67e509ee3c3bdcc421254d7c1"
DEST = Path(__file__).resolve().parents[1] / "design/font/newsreader"
WEIGHTS = {400: "Regular", 500: "Medium", 600: "Semibold", 700: "Bold"}
TR = "ÇĞİÖŞÜçğıöşü"


def prepare(path):
    if hashlib.sha256(path.read_bytes()).hexdigest() != SOURCE:
        raise ValueError("Expected the pinned upright Newsreader source")
    src = TTFont(path, recalcTimestamp=False)
    keep = set(range(0x20, 0x180)) | set(range(0x2000, 0x2040))
    keep.update(map(ord, "₺€−™°"))
    keep.intersection_update(src.getBestCmap())
    fonts = {}
    for weight, style in WEIGHTS.items():
        font = instantiateVariableFont(src, {"wght": weight, "opsz": 16})
        font.recalcTimestamp = False
        opt = subset.Options()
        opt.hinting = False  # TinyTTF rasterizes outlines without bytecode
        opt.layout_features = ["kern"]
        opt.name_IDs = [0, 1, 2, 3, 4, 5, 6, 8, 9, 11, 13, 14, 16, 17]
        sub = subset.Subsetter(options=opt)
        sub.populate(unicodes=keep)
        sub.subset(font)
        if "STAT" in font:
            del font["STAT"]
        for item in font["name"].names:
            # A distinct family identifies this adapted Latin screen subset.
            strings = {1: "Arctian Reader", 2: style, 3: "ArctianReader-" + style + "-1.003",
                       4: "Arctian Reader " + style, 6: "ArctianReader-" + style,
                       16: "Arctian Reader", 17: style}
            if item.nameID in strings:
                item.string = strings[item.nameID].encode(item.getEncoding())
        fonts[weight] = font

    # TinyTTF bases its line box on hhea (not OS/2). Include capitals with
    # diacritics and descenders; all roles use the same baseline proportions.
    spans = [font["glyf"][name] for font in fonts.values()
             for name in font.getBestCmap().values() if font["glyf"][name].numberOfContours]
    top = max(g.yMax for g in spans)
    bottom = min(g.yMin for g in spans)
    for weight, font in fonts.items():
        hhea = font["hhea"]
        hhea.ascent, hhea.descent = top, bottom
        out = DEST / f"{weight}.ttf"
        font.save(out)
        with TTFont(out) as check:
            assert check["OS/2"].usWeightClass == weight and "fvar" not in check
            assert all(ord(c) in check.getBestCmap() for c in TR)
            gpos = check["GPOS"].table
            assert gpos.Version == 0x10000
            assert any(lookup.LookupType == 2 for lookup in gpos.LookupList.Lookup)
            print(out.name, top, bottom, out.stat().st_size,
                  hashlib.sha256(out.read_bytes()).hexdigest())


if __name__ == "__main__":
    prepare(Path(sys.argv[1]))
