"""Pages from real notes: 687 photographed pages of GNHK, where somebody marked every word and its line.

    notes.py ink    <gnhk.parquet>... <out.npz> <part> <of>             the ink itself, traced. Only the order of writing is guessed
    notes.py layout <data folder> <gnhk.parquet>... <out.npz> <part> <of> <rounds>   the same places, filled with the letters of maker.py

Strokes that could be an underline or the paper's own line have the kind -1: nobody marked them, so nothing is learned from them.
"""
import glob, io, json, math, random, sys
import numpy as np


def save(path, pages):
    """[(strokes, order, line, word, kind, row)] in the form of maker.py"""
    P, F, O, L, W, K, R, G = [], [0], [], [], [], [], [], [0]
    for s, o, l, w, k, row in pages:
        for p in s:
            P.append(np.asarray(p, np.float32)); F.append(F[-1] + len(p))
        O += list(o); L += list(l); W += list(w); K += list(k); R += list(row); G.append(G[-1] + len(s))
    np.savez(path, xy=np.concatenate(P), start=np.array(F), order=np.array(O, float), line=np.array(L, np.int32), word=np.array(W, np.int32), kind=np.array(K, np.int8), row=np.array(R, np.int32), page=np.array(G))
    print(path, len(pages), 'pages', len(L), 'strokes', flush=True)


def words(annotations):
    """[(text, corners clockwise from the upper left, line, row)]. A wide gap ends a line, as it does in two columns,
    and a very wide one ends the row. Lines of one row may be found as one or as several: who can say"""
    WIDE, VERY = 1.5, 3.2                       # times the height of a word, with what goes above and below
    R = []
    for w in json.loads(annotations):
        if w['type'] != 'H' or w['text'].startswith('%') or not w['text'].strip():
            continue
        p = w['polygon']
        a = np.array([[p['x%d' % k], p['y%d' % k]] for k in range(4)], float)
        c = a.mean(0)
        a = a[np.argsort(np.arctan2(a[:, 1] - c[1], a[:, 0] - c[0]))]
        R.append([w['text'], np.roll(a, -int(np.argmin(a @ np.array([1, 1.]))), 0), w['line_idx'], w['line_idx']])
    new = 1000
    for l in {w[2] for w in R}:
        line = sorted((w for w in R if w[2] == l), key=lambda w: w[1][:, 0].mean())
        h = np.median([np.ptp(w[1][:, 1]) for w in line])
        for a, b in zip(line, line[1:]):
            gap = (b[1][:, 0].min() - a[1][:, 0].max()) / h
            new += 1
            b[2] = new if gap > WIDE else a[2]
            b[3] = new if gap > VERY else a[3]
    return R


def trace(sk):
    """Thin lines of a picture as strokes. Where they cross, the pen goes straight on"""
    at = set(zip(*[v.tolist() for v in np.nonzero(sk)]))
    nb = lambda p: [(p[0] + a, p[1] + b) for a in (-1, 0, 1) for b in (-1, 0, 1) if (a or b) and (p[0] + a, p[1] + b) in at]
    near = {p: nb(p) for p in at}
    knot, centre = {}, []                       # pixels of a crossing are one place
    for p in sorted(at):
        if len(near[p]) > 2 and p not in knot:
            todo, all_ = [p], []
            knot[p] = len(centre)
            while todo:
                q = todo.pop(); all_.append(q)
                for n in near[q]:
                    if len(near[n]) > 2 and n not in knot:
                        knot[n] = len(centre); todo.append(n)
            centre.append(np.mean(all_, 0))
    seen, R = set(), []                         # (points, place at the start, place at the end)

    def walk(p, n, start):
        L = [p, n] if start is None else [n]
        seen.add(n)
        last, cur = p, n
        while True:
            m = [z for z in near[cur] if z != last and (z in knot or z not in seen)]
            k = [z for z in m if z in knot and not (len(L) < 3 and knot[z] == start)]
            if k:
                return L, knot[k[0]]
            m = [z for z in m if z not in knot]
            if not m:
                return L, None
            last, cur = cur, m[0]
            seen.add(cur); L.append(cur)

    for p in sorted(knot):
        for n in near[p]:
            if n not in knot and n not in seen:
                L, e = walk(p, n, knot[p])
                R.append((np.array([centre[knot[p]], *L] + ([centre[e]] if e is not None else []), float)[:, ::-1], knot[p], e))
    for deg in (1, 2, 0):
        for p in sorted(at):
            if p in seen or p in knot or len(near[p]) != deg:
                continue
            seen.add(p)
            if not deg:
                R.append((np.array([p, p], float)[:, ::-1], None, None)); continue
            n = [z for z in near[p] if z not in seen]
            if n:
                L, e = walk(p, n[0], None)
                R.append((np.array(L + ([centre[e]] if e is not None else []), float)[:, ::-1], None, e))
    R = [r for r in R if len(r[0]) > 5 or (r[1] is None) == (r[2] is None)]         # no splinters
    ends = {}
    for k, (a, s, e) in enumerate(R):
        for z, c in ((0, s), (-1, e)):
            if c is not None:
                ends.setdefault(c, []).append((k, z))
    link = {}
    for v in ends.values():
        d = []
        for k, z in v:
            a = R[k][0] if z == 0 else R[k][0][::-1]
            u = a[min(8, len(a) - 1)] - a[0]
            d.append(u / max(np.hypot(*u), 1e-6))
        used = set()
        for q, i, j in sorted((float(d[i] @ d[j]), i, j) for i in range(len(v)) for j in range(i)):
            if q < -.2 and i not in used and j not in used and v[i][0] != v[j][0]:
                used |= {i, j}; link[v[i]] = v[j]; link[v[j]] = v[i]
    done, out = set(), []
    for k in sorted(range(len(R)), key=lambda k: ((k, 0) in link) + ((k, -1) in link)):
        cur, pts = (k, 0 if (k, 0) not in link else -1), []
        while cur and cur[0] not in done:
            done.add(cur[0])
            a = R[cur[0]][0]
            pts.append(a if cur[1] == 0 else a[::-1])
            cur = link.get((cur[0], -1 if cur[1] == 0 else 0))
        if pts:
            a = np.vstack(pts)
            if len(a) > 4:                      # a pen doesn't walk in steps
                b = np.pad(a, ((2, 2), (0, 0)), 'edge')
                a = np.r_[a[:1], ((b[:-4] + b[1:-3] + b[2:-2] + b[3:-1] + b[4:]) / 5)[1:-1], a[-1:]]
            out.append(a[np.r_[0:len(a) - 1:3, len(a) - 1]] if len(a) > 1 else a)
    return out


def rows(files, part, of):
    import pyarrow.parquet as q
    n = 0
    for f in files:
        t = q.read_table(f)
        for i in range(t.num_rows):
            if n % of == part:
                yield t, i
            n += 1


def ink(files, part, of):
    from PIL import Image, ImageOps
    from skimage.filters import gaussian, threshold_sauvola
    from skimage.morphology import remove_small_objects, skeletonize
    S = []
    for t, i in rows(files, part, of):
        W = words(t['annotations'][i].as_py())
        if len(W) < 4:
            continue
        im = Image.open(io.BytesIO(t['image'][i].as_py()['bytes']))
        far = np.concatenate([p for _, p, *_ in W]).max(0)
        up = ImageOps.exif_transpose(im)
        im = (up if far[0] <= up.width + 2 and far[1] <= up.height + 2 else im).convert('L')
        h = np.median([(np.hypot(*(p[3] - p[0])) + np.hypot(*(p[2] - p[1]))) / 2 for _, p, *_ in W])
        k = min(1, 42 / h)
        im = im.resize((round(im.width * k), round(im.height * k)), Image.LANCZOS)
        g = gaussian(np.asarray(im, float) / 255, .7)
        b = g < threshold_sauvola(g, 31, k=.15)
        s, l, wd, kd, ro = [], [], [], [], []
        for n, (_, p, li, row) in enumerate(W):
            p = p * k
            x0, y0 = np.maximum(np.floor(p.min(0)), 0).astype(int)
            x1, y1 = np.ceil(p.max(0)).astype(int) + 1
            c = b[y0:y1, x0:x1]
            if c.size < 30:
                continue
            yy, xx = np.mgrid[y0:y0 + c.shape[0], x0:x0 + c.shape[1]]
            inside = np.ones(c.shape, bool)
            for a in range(4):
                e = p[(a + 1) % 4] - p[a]
                inside &= (xx - p[a][0]) * e[1] - (yy - p[a][1]) * e[0] <= 1
            for a in sorted(trace(skeletonize(remove_small_objects(c & inside, max_size=6))), key=lambda a: a[:, 0].min()):
                w, hh = np.ptp(a, axis=0)
                flat = w > .45 * (x1 - x0) and hh < .16 * w and x1 - x0 > 20
                if flat and w > .7 * (x1 - x0) and hh < .1 * w:
                    continue
                s.append((a[::-1] if a[0, 0] > a[-1, 0] else a) + [x0, y0]); l.append(li); wd.append(n); kd.append(-1 if flat else 0); ro.append(row)
        if len(s) > 10:
            S.append((s, range(len(s)), l, wd, kd, ro))
    return S


def refill(W, hand, r, sign=None):
    """The words at their places, in another hand. `sign`: one letter of a script without spaces"""
    s, l, wd = [], [], []
    tall = {}
    for _, p, li, _ in W:
        tall.setdefault(li, []).append((np.hypot(*(p[3] - p[0])) + np.hypot(*(p[2] - p[1]))) / 2)
    row = {li: ro for _, _, li, ro in W}
    for n, (text, p, li, _) in enumerate(W):
        if sign:
            H = np.median(tall[li]) * .85
            a, b = (p[0] + p[3]) / 2, (p[1] + p[2]) / 2
            far = np.hypot(*(b - a))
            m = max(1, round(far / H / 1.05))
            u = (b - a) / max(far, 1e-6)
            if far < .35 * H:                   # a dot or a comma
                g = [np.array([[0, .3], [.05, .4]])]; m = 1
                s += [a + q * H for q in g]; l += [li]; wd += [n]
                continue
            step = max(far / m, .8 * H)
            for k in range(m):
                o = a + u * step * k + np.array([-u[1], u[0]]) * H * (r.gauss(0, .05) - .5)
                z = H * (1 + r.gauss(0, .08))
                for q in sign():
                    s.append(o + (q[:, :1] * u + q[:, 1:] * np.array([-u[1], u[0]])) * z); l.append(li); wd.append(n)
            continue
        g, _ = hand.strokes(list(text), 1)
        if not g:
            continue
        a = np.concatenate(g)
        lo, hi = a.min(0), a.max(0)
        hi = np.maximum(hi, lo + 1e-3)
        for z in g:
            u = (z - lo) / (hi - lo)
            x, y = u[:, :1], u[:, 1:]
            s.append((1 - x) * (1 - y) * p[0] + x * (1 - y) * p[1] + x * y * p[2] + (1 - x) * y * p[3]); l.append(li); wd.append(n)
    return s, range(len(s)), l, wd, [0] * len(s), [row[li] for li in l]


def layout(data, files, part, of, rounds):
    import maker
    maker.DATA = data
    L, S = maker.Letters(), []
    R = [W for W in (words(t['annotations'][i].as_py()) for t, i in rows(files, part, of)) if len(W) > 3]
    r = random.Random(part)
    for _ in range(rounds):
        for W in R:
            h = maker.Hand(r, L)
            sign = None
            if h.script == 'zh' or h.script == 'mix' and r.random() < .5:
                sign = lambda: L.chinese(r.choice(L.common) if r.random() < .6 else r.choice(L.zhall))
            elif h.script == 'ko':
                sign = lambda: L.korean(r)
            elif h.script == 'invented':
                W = [(''.join(r.choice(h.keys) for _ in t), *rest) for t, *rest in W]
            s = refill(W, h, r, sign)
            if len(s[0]) > 3:
                S.append(s)
    return S


if __name__ == '__main__':
    what, a = sys.argv[1], sys.argv[2:]
    if what == 'ink':
        save(a[-3], ink(a[:-3], int(a[-2]), int(a[-1])))
    else:
        save(a[-4], layout(a[0], a[1:-4], int(a[-3]), int(a[-2]), int(a[-1])))
