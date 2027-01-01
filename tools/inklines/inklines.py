"""The line finder of the app for Python, and how well it does on pages whose lines are known.

    inklines.py test   <weights.bin> <pages.npz>...
    inklines.py export <pages.npz> <strokes> <file>      pages beside each other, for speed.cpp
"""
import ctypes, os, sys
import numpy as np

HERE = os.environ.get('INKLINES', os.path.dirname(os.path.abspath(__file__)))
lib = ctypes.CDLL(HERE + '/libinklines.so')
lib.lines.restype = ctypes.c_double
NV, EV, K = 24, 12, 20
ptr = lambda a: a.ctypes.data_as(ctypes.c_void_p)


def features(xy, start, order):
    n = len(start) - 1
    f, t, e = np.zeros((n, NV), np.float32), np.zeros((n, K), np.int32), np.zeros((n, K, EV), np.float32)
    lib.features(n, ptr(start), ptr(xy), ptr(order), ptr(f), ptr(t), ptr(e))
    return f, t, e


def find(xy, start, order):
    """line, kind, word of each stroke, (slope, x, y, height) of each line, milliseconds"""
    n = len(start) - 1
    l, k, w, a = np.zeros(n, np.int32), np.zeros(n, np.int32), np.zeros(n, np.int32), np.zeros((n, 4))
    ms = lib.lines(n, ptr(start), ptr(xy), ptr(order), ptr(l), ptr(k), ptr(w), ptr(a))
    return l, k, w, a, ms


class Pages:
    def __init__(self, files):
        self.d = [dict(np.load(f)) for f in files]
        self.at = [(i, j) for i, d in enumerate(self.d) for j in range(len(d['page']) - 1)]

    def __len__(self):
        return len(self.at)

    def __getitem__(self, k):
        i, j = self.at[k]
        d = self.d[i]
        a, b = d['page'][j], d['page'][j + 1]
        s = d['start'][a:b + 1]
        return np.ascontiguousarray(d['xy'][s[0]:s[-1]], np.float64), np.ascontiguousarray(s - s[0], np.int32), np.ascontiguousarray(d['order'][a:b], np.float64), d['line'][a:b], d['word'][a:b], d['kind'][a:b], d.get('row', d['line'])[a:b]


def test(pages, name='', most=1200):
    lines = exact = nearly = words = wexact = strokes = right = lost = made = 0
    ms, off = 0, []
    for k in range(min(len(pages), most)):
        xy, st, o, l, w, kd, row = pages[k]
        gl, gk, gw, about, t = find(xy, st, o)
        ms += t
        text = (kd >= 0) & (kd < 2)
        x0 = np.minimum.reduceat(xy[:, 0], st[:-1]); x1 = np.maximum.reduceat(xy[:, 0], st[:-1])
        y0 = np.minimum.reduceat(xy[:, 1], st[:-1]); y1 = np.maximum.reduceat(xy[:, 1], st[:-1])
        for (truth, got, which) in ((l, gl, 0), (w, gw, 1)):
            ids, size = np.unique(truth[text], return_counts=True)
            # a line is right if all its strokes have the same number and nobody else has it
            pair = np.unique(np.c_[truth[text], got[text]], axis=0)
            gsize = np.bincount(got[(got >= 0) & (kd >= 0)], minlength=1)
            alone = {}
            for a, b in pair:
                alone.setdefault(a, []).append(b)
            # or if it came together with others of its row, all of them whole
            full = {}
            if not which:
                home = dict(zip(truth[text], row[text]))
                whole = {i: len(alone[i]) == 1 and alone[i][0] >= 0 for i in ids}
                for i, s in zip(ids, size):
                    g = alone[i][0]
                    full.setdefault(g, []).append((i, s))
                full = {g: sum(s for _, s in v) for g, v in full.items() if all(whole[i] for i, _ in v) and len({home[i] for i, _ in v}) == 1}
            ok = sum(len(alone[i]) == 1 and alone[i][0] >= 0 and gsize[alone[i][0]] in (s, full.get(alone[i][0])) for i, s in zip(ids, size))
            if which:
                words += len(ids); wexact += ok
            else:
                lines += len(ids); exact += ok
                # Cut where there is a wide gap: it is read as well, in two parts
                for i, s in zip(ids, size):
                    if len(alone[i]) > 1 and sum(gsize[g] for g in alone[i]) == s:
                        part = []
                        for g in alone[i]:
                            m = (truth == i) & (got == g) & text
                            part.append((x0[m].min(), x1[m].max(), y1[m].max() - y0[m].min()))
                        part.sort()
                        nearly += all(b[0] - a[1] > np.median([q[2] for q in part]) for a, b in zip(part, part[1:]))
        strokes += len(kd)
        right += int((gk == kd)[kd >= 0].sum())
        lost += int((text & (gk >= 2)).sum())
        made += int(((kd >= 2) & (gk < 2)).sum())
    print('%-26s %5d pages  lines %5.1f %% (%5.1f %% with wide gaps)  words %5.1f %%  kinds %5.1f %%  (writing taken for a drawing %.2f %%, the other way %.2f %%)  %.1f us a stroke' % (
        name, min(len(pages), most), 100 * exact / max(1, lines), 100 * (exact + nearly) / max(1, lines), 100 * wexact / max(1, words), 100 * right / strokes, 100 * lost / strokes, 100 * made / strokes, 1000 * ms / strokes), flush=True)
    return exact / max(1, lines)


def load(path):
    b = open(path, 'rb').read()
    assert lib.weights(b, len(b)), 'these weights do not fit'


def export(file, n, path):
    P, out = Pages([file]), open(path, 'w')
    k = got = 0
    while got < n:
        xy, st, o, *_ = P[k]
        x, y = k % 4 * 1500, k // 4 * 1200
        for i in np.argsort(o, kind='stable')[:n - got]:
            print(' '.join('%.1f' % v for v in (xy[st[i]:st[i + 1]] - xy.min(0) + [x, y]).ravel()), file=out)
            got += 1
        k += 1


if __name__ == '__main__':
    if sys.argv[1] == 'export':
        export(sys.argv[2], int(sys.argv[3]), sys.argv[4])
    else:
        load(sys.argv[2])
        for f in sys.argv[3:]:
            test(Pages([f]), os.path.basename(f)[:-4])
