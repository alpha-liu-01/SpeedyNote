"""show.py <pages.npz> <picture.png> [first page]: nine pages, each line in its own colour. Drawings grey, rulings black, math thick"""
import sys, colorsys
import numpy as np
from PIL import Image, ImageDraw
d = np.load(sys.argv[1])
first = int(sys.argv[3]) if len(sys.argv) > 3 else 0
W = 640
im = Image.new('RGB', (3 * W, 3 * W), 'white')
g = ImageDraw.Draw(im)
for k in range(9):
    a, b = d['page'][first + k], d['page'][first + k + 1]
    P = [d['xy'][d['start'][i]:d['start'][i + 1]] for i in range(a, b)]
    X = np.concatenate(P)
    lo, s = X.min(0), (W - 24) / max(np.ptp(X, axis=0).max(), 1)
    o = np.array([k % 3, k // 3]) * W + 12
    for i, p in zip(range(a, b), P):
        l, t = int(d['line'][i]), d['kind'][i]
        c = (150, 150, 150) if t == 3 else (0, 0, 0) if t == 2 else tuple(int(255 * v) for v in colorsys.hsv_to_rgb(l * .381 % 1, 1, .75))
        q = [tuple(v) for v in (p - lo) * s + o]
        g.line(q if len(q) > 1 else q * 2, fill=c, width=2 if t == 1 else 1)
    g.rectangle((k % 3 * W, k // 3 * W, k % 3 * W + W, k // 3 * W + W), outline=(200, 200, 200))
im.save(sys.argv[2])
