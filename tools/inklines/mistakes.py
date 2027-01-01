"""mistakes.py <weights.bin> <pages.npz> <picture.png>: the nine pages with the most wrong lines, each found line in its own colour.
Red boxes: a line that wasn't found exactly. Grey: taken for a drawing, black: for a ruling"""
import colorsys, sys
import numpy as np
weights, file, out = sys.argv[1:4]
from PIL import Image, ImageDraw
from inklines import Pages, find, load
load(weights)
V = Pages([file]); R = []
for k in range(len(V)):
    xy, st, o, l, w, kd, row = V[k]
    g, gk, *_ = find(xy, st, o)
    bad = [a for a in np.unique(l[kd < 2]) if len(set(g[l == a])) > 1 or len(set(row[g == g[l == a][0]])) > 1]
    R.append((len(bad) / max(1, len(np.unique(l))), k, bad, g, gk))
R.sort(key=lambda r: -r[0])
if len(R) > 27: R = R[len(R) // 12::max(1, len(R) // 20)]
W = 640
im = Image.new('RGB', (3 * W, 3 * W), 'white'); d = ImageDraw.Draw(im)
for n, (_, k, bad, g, gk) in enumerate(R[:9]):
    xy, st, o, l, w, kd, row = V[k]
    lo, s = xy.min(0), (W - 24) / max(np.ptp(xy, axis=0).max(), 1)
    at = np.array([n % 3, n // 3]) * W + 12
    for i in range(len(st) - 1):
        q = [tuple(v) for v in (xy[st[i]:st[i + 1]] - lo) * s + at]
        c = (160, 160, 160) if gk[i] == 3 else (0, 0, 0) if gk[i] == 2 else tuple(int(255 * v) for v in colorsys.hsv_to_rgb(g[i] * .381 % 1, 1, .75))
        d.line(q if len(q) > 1 else q * 2, fill=c, width=2 if gk[i] == 1 else 1)
    for a in bad:
        p = np.concatenate([xy[st[i]:st[i + 1]] for i in np.nonzero(l == a)[0]])
        d.rectangle([*((p.min(0) - lo) * s + at - 1), *((p.max(0) - lo) * s + at + 1)], outline=(255, 150, 150))
    d.rectangle((n % 3 * W, n // 3 * W, n % 3 * W + W, n // 3 * W + W), outline=(200, 200, 200))
im.save(out)
