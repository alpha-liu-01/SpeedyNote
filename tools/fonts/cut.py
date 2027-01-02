#!/usr/bin/env python3
"""cut.py <font.ttf> <new.ttf> : a Chinese font with the signs that people write, without the rest

Kept: Latin, Greek and Cyrillic letters, signs, kana, and the characters of GB 2312 and Big5
(simplified and traditional Chinese, and nearly all of Japanese). Hints go, as small text is smoothed
on all systems. Needs fontTools. See resources/fonts/README.md
"""
import sys
from fontTools import subset
from fontTools.ttLib import TTFont

RANGES = [(0x20, 0x250), (0x370, 0x460), (0x1E00, 0x1F00), (0x2010, 0x2040), (0x2070, 0x20B0), (0x20AC, 0x20AD),
          (0x2190, 0x2270), (0x2460, 0x2480), (0x25A0, 0x2610), (0x3000, 0x3100), (0xFF00, 0xFFF0)]


def signs():
    wanted = {code for first, end in RANGES for code in range(first, end)}
    for name, firsts, seconds in (("gb2312", range(0xA1, 0xF8), [*range(0xA1, 0xFF)]),
                                  ("big5", range(0xA1, 0xFA), [*range(0x40, 0x7F), *range(0xA1, 0xFF)])):
        for a in firsts:
            for b in seconds:
                try:
                    wanted.add(ord(bytes([a, b]).decode(name)))
                except UnicodeDecodeError:
                    pass
    return wanted


options = subset.Options()
options.hinting = False
options.layout_features = ["*"]
options.name_IDs = ["*"]  # its authors and its licence stay in it
options.notdef_outline = True
font = TTFont(sys.argv[1])
cutter = subset.Subsetter(options)
cutter.populate(unicodes=signs())
cutter.subset(font)
font.save(sys.argv[2])
print(sys.argv[2], len(font.getBestCmap()), "signs")
