"""Makes pages of handwriting to train the line finder with. Nothing here looks nice; what counts is that a
network that can sort these strokes can sort anybody's.

Letters: 40 people of UJI Pen Characters 2 (real pens), the Hershey letters, Chinese characters of hanzi-writer-data,
Korean syllables put together here, and alphabets that don't exist. Drawings: real ones of Quick, Draw!, and lines,
axes, tables and boxes made here. See README.md for where they come from and their licences.

    maker.py <data folder> <out file> <number of the part> <seconds>
"""
import glob, json, math, os, random, sys
import numpy as np

WRITING, MATH, RULING, DRAWING = range(4)
DATA = ''
COMMON = '的一是不了在人有我他这个们中来上大为和国地到以说时要就出会可也你对生能而子那得于着下自之年过发后作里用道行所然家种事成方多经么去法学如都同现当没动面起看定天分还进好小部其些主样理心她本前开但因只从想实日军者意无力它与长把机十民第公此已工使情明性知全三又关点正业外将两高间由问很最重并物手应战向头文体政美相见被利什二等产或新己制身果加西斯月话合回特代内信表化老给世位次度门任常先海通教儿原东声提立及比员解水名真论处走义各入几口认条平系气题活尔更别打女变四神总何电数安少报才结反受目太量再感建务做接必场件计管期市直德资命山金指克许统区保至队形社便空决治展马科司五基眼书非则听白却界达光放强即像难且权思王象完设式色路记南品住告类求据程北边死张该交规万取拉格望觉术领共确传师观清今切院让识候带导争运'

# ------------------------------------------------------------------------------------------------ letters


def dense(p, step=0.12, most=14):
    """Points at even distances"""
    p = np.asarray(p, float)
    if len(p) < 2:
        return p
    d = np.r_[0, np.cumsum(np.hypot(*np.diff(p, axis=0).T))]
    if d[-1] <= 0:
        return p[:1]
    t = np.linspace(0, d[-1], int(np.clip(d[-1] / step + 2, 2, most)))
    return np.c_[np.interp(t, d, p[:, 0]), np.interp(t, d, p[:, 1])]


class Letters:
    """Alphabets. A letter is a list of strokes; the line it stands on is y = 0.7, a capital is about 0.7 high"""

    def __init__(self, people='trn'):
        self.uji = {}
        writer = key = None
        for l in open(DATA + '/uji/ujipenchars2.txt', encoding='utf8'):
            if l.startswith('WORD'):
                _, c, who = l.split()
                writer = who[:11] if who.startswith(people) else None
                if writer:
                    key = self.uji.setdefault(writer, {}).setdefault(c, [])
                    key.append([])
            elif writer and 'POINTS' in l:
                v = np.array(l.split('#')[1].split(), float).reshape(-1, 2)
                key[-1].append(v)
        for w, abc in self.uji.items():
            low = [max(s[:, 1].max() for s in g) for c in 'aonxcemr' for g in abc.get(c, [])]
            top = [min(s[:, 1].min() for s in g) for c in 'aonxcemr' for g in abc.get(c, [])]
            base, k = np.median(low), 0.42 / max(1, np.median(low) - np.median(top))
            for c, gs in abc.items():
                for i, g in enumerate(gs):
                    left = min(s[:, 0].min() for s in g)
                    gs[i] = [dense((s - [left, base]) * k + [0, 0.7]) for s in g]
        from HersheyFonts import HersheyFonts
        self.hershey = {}
        for f in ('futural', 'futuram', 'rowmans', 'scripts', 'scriptc', 'cursive', 'timesi', 'timesr', 'greeks', 'cyrillic', 'japanese', 'symbolic', 'mathupp', 'mathlow'):
            h = HersheyFonts()
            try:
                h.load_default_font(f)
            except Exception:
                continue
            abc = {}
            for c in map(chr, range(33, 127)):
                g = [np.array(s, float) for s in h.strokes_for_text(c)]
                if g:
                    abc[c] = g
            ref = [s for c in 'HEIx' for s in abc.get(c, [])] or [s for g in abc.values() for s in g]
            y = np.concatenate(ref)[:, 1]
            k = 0.7 / max(1, y.max() - y.min())
            if f == 'japanese':     # its signs hang in different heights
                k = 0.6 / max(1, np.median([np.ptp(np.concatenate(g)[:, 1]) for g in abc.values()]))
                y = np.array([np.median([np.concatenate(g)[:, 1].max() for g in abc.values()])])
            for c, g in abc.items():
                left = min(s[:, 0].min() for s in g)
                abc[c] = [dense((s - [left, y.max()]) * k + [0, 0.7]) for s in g]
            self.hershey[f] = abc
        self.zh, self.hw = {}, DATA + '/hw/package/'
        self.zhall = [f[:-5] for f in sorted(os.listdir(self.hw)) if f.endswith('.json') and len(f) == 6 and ord(f[0]) > 0x4e00]
        self.common = [c for c in COMMON if c in set(self.zhall)]
        # A few strokes for each Korean letter, in a square
        J = dict(g='0,.1 .9,.1 .8,1', n='.1,0 .1,.9 1,.9', d='.1,.1 .9,.1;.1,.1 .1,.9 1,.9', r='.1,.1 .9,.1 .9,.5 .1,.5 .1,.95 1,.95', m='.1,.1 .1,.9;.1,.1 .9,.1 .9,.9;.1,.9 .9,.9', b='.1,0 .1,1;.9,0 .9,1;.1,.5 .9,.5;.1,1 .9,1',
                 s='.5,0 .4,.5 0,1;.45,.4 1,1', o='.5,.05 .1,.3 .1,.7 .5,.95 .9,.7 .9,.3 .5,.05', j='.1,.1 .9,.1 .5,.5 0,1;.5,.5 1,1', c='.4,0 .6,.05;.1,.25 .9,.25 .5,.6 0,1;.5,.6 1,1', k='0,.1 .9,.1 .8,1;.1,.5 .85,.5', t='.1,.1 .9,.1;.1,.5 .9,.5;.1,.1 .1,.9 1,.9', p='.1,.1 .9,.1;.3,.1 .3,.9;.7,.1 .7,.9;0,.9 1,.9', h='.4,0 .6,.05;.1,.25 .9,.25;.5,.4 .2,.6 .3,.95 .7,.95 .8,.6 .5,.4')
        V = dict(a='.3,0 .3,1;.3,.5 .9,.5', eo='.7,0 .7,1;.1,.5 .7,.5', i='.5,0 .5,1', ya='.3,0 .3,1;.3,.35 .9,.35;.3,.65 .9,.65', e='.3,0 .3,1;0,.5 .3,.5;.8,0 .8,1')
        H = dict(o='.5,.1 .5,.7;0,.7 1,.7', u='0,.3 1,.3;.5,.3 .5,1', eu='0,.5 1,.5', yo='.3,.1 .3,.7;.7,.1 .7,.7;0,.7 1,.7')
        cut = lambda t: [np.array([list(map(float, q.split(','))) for q in s.split()]) for s in t.split(';')]
        self.ko = [{k: cut(t) for k, t in d.items()} for d in (J, V, H)]

    def chinese(self, c):
        if c not in self.zh:
            g = json.load(open(self.hw + c + '.json'))['medians']
            self.zh[c] = [dense(np.array([(x / 1024, (900 - y) / 1024 - .05) for x, y in s])) for s in g]
        return self.zh[c]

    def korean(self, r):
        J, V, H = self.ko
        put = lambda g, x, y, w, h: [dense(s * [w, h] + [x, y]) for s in g]
        last = r.random() < .45
        h = .5 if last else .9
        if r.random() < .65:
            g = put(r.choice(list(J.values())), 0, 0, .5, h * .9) + put(r.choice(list(V.values())), .55, -.05, .4, h)
        else:
            g = put(r.choice(list(J.values())), .15, 0, .65, h * .5) + put(r.choice(list(H.values())), 0, h * .5, .95, h * .5)
        return g + (put(r.choice(list(J.values())), .15, .55, .65, .35) if last else [])


def invented(r):
    """An alphabet that nobody uses: the network shouldn't rely on shapes it knows"""
    abc = {}
    strokes, tall = r.choice((1, 1, 2, 3)), r.uniform(.25, .9)
    for c in 'abcdefghijklmnopqrstuvwxyz':
        w, g = r.uniform(.2, .7), []
        h = tall if r.random() < .3 else min(tall, .45)
        for _ in range(r.randint(1, strokes)):
            n = r.choice((1, 2, 3, 3, 4))
            p = np.array([[r.uniform(0, w), .7 - r.uniform(0, h)] for _ in range(n)])
            if r.random() < .15:
                p = np.array([[r.uniform(0, w), r.uniform(-.15, .85)]])
            if n > 2 and len(p) > 2:    # round it
                t = np.linspace(0, n - 1, 12)
                p = np.c_[np.interp(t, range(n), p[:, 0]), np.interp(t, range(n), p[:, 1])]
                p[1:-1] = (p[:-2] + 2 * p[1:-1] + p[2:]) / 4
            g.append(p)
        x = min(s[:, 0].min() for s in g)
        abc[c] = [s - [x, 0] for s in g]
    return abc


class Hand:
    """How somebody writes: one of the alphabets, and habits"""

    def __init__(self, r, letters, script=None):
        self.r, self.L = r, letters
        self.script = script or r.choices(('latin', 'zh', 'mix', 'ko', 'invented'), (46, 26, 12, 5, 11))[0]
        q = r.random()
        if self.script == 'invented':
            self.abc = invented(r)
        elif q < .55:
            self.abc = letters.uji[r.choice(sorted(letters.uji))]
        else:
            self.abc = letters.hershey[r.choices(('futural', 'futuram', 'rowmans', 'scripts', 'scriptc', 'cursive', 'timesi', 'cyrillic', 'japanese', 'greeks'), (20, 4, 8, 20, 6, 8, 3, 6, 6, 3))[0]]
        self.keys = [c for c in self.abc if c.isalpha()] or list(self.abc)
        wild = r.choice((.15, .4, .7, 1, 1.4)) * r.uniform(.6, 1.2)
        self.size = .17 * wild * r.random()         # size of each letter
        self.jump = .13 * wild * r.random()         # up and down
        self.wave = .05 * wild * r.random()         # shaky
        self.slant = r.gauss(0, .2) * wild
        self.gap = r.uniform(.03, .2) if r.random() < .8 else r.uniform(.2, .45)
        self.space = r.uniform(.3, .75) if r.random() < .8 else r.uniform(.75, 1.25)
        self.tie = r.choice((0, 0, .1, .35, .85)) if self.script != 'zh' else r.choice((0, 0, .1, .3, .5))
        self.late = r.random() < .5                 # dots and crosses after the word
        self.narrow = r.uniform(.75, 1.15)
        self.loose = r.uniform(.98, 1.25)           # between Chinese characters
        self.pitch = r.choice((r.uniform(1.0, 1.3), r.uniform(1.15, 1.6), r.uniform(1.4, 2.4)))

    def letter(self, c):
        r = self.r
        if c == 'zh':
            return self.L.chinese(r.choice(self.L.common) if r.random() < .65 else r.choice(self.L.zhall)), 1.0
        if c == 'ko':
            return self.L.korean(r), 1.0
        g = self.abc.get(c) or self.L.hershey['futural'].get(c)
        if g and isinstance(g[0], list):
            g = r.choice(g)
        if not g:
            return [], .3
        return g, max(s[:, 0].max() for s in g)

    def word(self, script, n):
        """What is in one word: a list of letters"""
        r = self.r
        q = r.random()
        if q < .1:
            return [r.choice('0123456789') for _ in range(r.randint(1, 5))] + ([r.choice('.,)%-') ] if r.random() < .3 else [])
        if script in ('zh', 'ko'):
            return [script] * n + ([r.choice(',.?!:')] if r.random() < .12 else [])
        w = [r.choice(self.keys) for _ in range(n)]
        if self.script != 'invented' and 'a' in self.abc and r.random() < .85:
            w = [c.lower() if i or r.random() < .85 else c.upper() for i, c in enumerate(w)]
            w = [r.choice('etaoinshrdlucmfwypvbgk') if r.random() < .8 else c for c in w]
        return w + ([r.choice('.,:;!?)-"')] if r.random() < .15 else [])

    def strokes(self, letters, S):
        """One word from (0, 0) on: [strokes], width"""
        r, out, late, x = self.r, [], [], 0.0
        for c in letters:
            wide = c in ('zh', 'ko')
            g, w = self.letter(c)
            k = max(.35, 1 + r.gauss(0, self.size))
            dy = r.gauss(0, self.jump)
            a, b, e, f = (r.uniform(0, 6.3) for _ in range(4))
            new = []
            for s in g:
                u, v = s[:, 0], s[:, 1]
                px = u + self.wave * (np.sin(v * 5 + a) + .6 * np.sin(u * 9 + b)) - self.slant * (v - .7)
                py = v + self.wave * (np.sin(u * 5 + e) + .6 * np.sin(v * 9 + f))
                new.append(np.c_[x + px * k * (1 if wide else self.narrow), .7 + (py - .7) * k + dy])
            if len(new) > 1 and self.late and not wide:
                size = [np.ptp(s, axis=0).max() for s in new]
                small = [i for i, v in enumerate(size) if v < .3 * max(size) or (i and len(new) == 2)]
                late += [new[i] for i in small]
                new = [s for i, s in enumerate(new) if i not in small]
            for s in new:
                if out and r.random() < self.tie and np.hypot(*(out[-1][-1] - s[0])) < (.9 if wide else .7):
                    out[-1] = np.vstack([out[-1], s])
                else:
                    out.append(s)
            x += k * (self.loose if wide else w * self.narrow + self.gap)
        return [s * S for s in out + late], x * S


# ------------------------------------------------------------------------------------------------ formulas


class Formula:
    """A random formula. Parts are (strokes, width, above, below) around the height of a minus sign, for size 1"""

    def __init__(self, r, hand):
        self.r, self.h = r, hand
        self.letters = 'abcdefghijkmnpqrstuvwxyz'
        self.greek = hand.L.hershey['greeks']
        self.wordy = .5 if r.random() < .22 else 0      # cost = price / number

    def sign(self, c):
        r = self.r
        if c in '+-=':
            w = r.uniform(.3, .5)
            g = {'+': [[(0, 0), (w, 0)], [(w / 2, -w / 2), (w / 2, w / 2)]], '-': [[(0, 0), (w, 0)]], '=': [[(0, -.09), (w, -.09)], [(0, .1), (w, .1)]]}[c]
        elif c in '(|[{)]}':
            t, b = -.5, .5
            d = .16 if c in '([{' else -.16
            x = .16 if c in ')]}' else 0
            g = [[(x + d, t), (x, t * .5), (x, b * .5), (x + d, b)]] if c in '()' else [[(x + d, t), (x, t), (x, b), (x + d, b)]] if c in '[]' else [[(0, t), (0, b)]] if c == '|' else [[(x + d, t), (x + d / 2, t * .8), (x + d / 2, -.1), (x, 0), (x + d / 2, .1), (x + d / 2, b * .8), (x + d, b)]]
        elif c == 'to':
            g = [[(0, 0), (.6, 0)], [(.42, -.13), (.6, 0), (.42, .13)]] if r.random() < .6 else [[(0, 0), (.6, 0), (.42, -.13), (.6, 0), (.42, .13)]]
        elif c == '<':
            g = [[(.4, -.25), (0, 0), (.4, .25)]] + ([[(0, .36), (.4, .36)]] if r.random() < .5 else [])
        elif c == '>':
            g = [[(0, -.25), (.4, 0), (0, .25)]] + ([[(0, .36), (.4, .36)]] if r.random() < .5 else [])
        elif c == '.':
            g = [[(.05, 0), (.07, .03)]]
        elif c == 'inf':
            t = np.linspace(0, 2 * math.pi, 14)
            g = [np.c_[.3 + .3 * np.cos(t), .14 * np.sin(2 * t)]]
        elif c == '~':
            g = [[(0, .05), (.12, -.08), (.28, .06), (.42, -.05)]] * 2
            g[1] = [(x, y + .17) for x, y in g[1]]
        else:
            raise KeyError(c)
        return self.pack([dense(np.array(s, float)) for s in g])

    @staticmethod
    def pack(g):
        a = np.concatenate(g)
        lo, hi = a.min(0), a.max(0)
        return [s - [lo[0], 0] for s in g], hi[0] - lo[0], -lo[1], hi[1]

    def atom(self):
        r = self.r
        q = r.random()
        if r.random() < self.wordy:
            g, x = [], 0
            for _ in range(r.choice((1, 1, 2))):
                zh = self.h.script == 'zh'
                s, w = self.h.strokes(self.h.word('zh' if zh else 'latin', r.randint(1, 4) if zh else r.randint(3, 10)), .8)
                g += [p + [x, 0] for p in s]
                x += w + .35
            if g:
                return self.pack([p + [0, -.34] for p in g])
        if q < .12:
            g = r.choice([v for c, v in self.greek.items() if c.islower()])
        else:
            n = r.choice((1, 1, 1, 2, 3)) if q < .5 else 1
            gs, x = [], 0
            for _ in range(n):
                g, w = self.h.letter(r.choice('0123456789') if q < .5 else r.choice(self.letters) if r.random() < .85 else r.choice('ABCDEFGHKLMNPRSTUVWX'))
                gs += [s + [x, 0] for s in g]
                x += w + .07
            g = gs
        if not g:
            return self.sign('-')
        wave = self.h.wave
        return self.pack([s + [0, -.42] + wave * np.sin(s[:, ::-1] * 6 + r.uniform(0, 6)) for s in g])

    def beside(self, parts):
        out, x, up, lo = [], 0, 0, 0
        for g, w, u, d in parts:
            dy = self.r.gauss(0, .03)
            out += [s + [x, dy] for s in g]
            x += w + self.r.uniform(.05, .22)
            up, lo = max(up, u), max(lo, d)
        return out, x, up, lo

    def put(self, p, x, y, k):
        return [s * k + [x, y] for s in p[0]]

    def term(self, deep):
        r = self.r
        q = r.random()
        if deep <= 0 or q < .42:
            a = self.atom()
            if deep > 0 and r.random() < .45:      # power or index
                b = self.beside([self.term(0) for _ in range(r.choice((1, 1, 2)))])
                k = r.uniform(.45, .7)
                up = r.random() < .6
                y = -a[2] * .8 - b[3] * k * .6 if up else a[3] * .9 + b[2] * k * .5
                g = a[0] + self.put(b, a[1] + .04, y, k)
                return self.pack(g)
            return a
        if q < .62:                                 # a fraction
            a, b = self.sum(deep - 1, r.choice((2, 2, 3, 4))), self.sum(deep - 1, r.choice((1, 2, 2, 3)))
            k = r.uniform(.65, 1)
            w = max(a[1], b[1]) * k + r.choice((.15, .15, r.uniform(.1, .9), r.uniform(.5, 2)))
            gap, low = r.uniform(.08, .2) if r.random() < .6 else r.uniform(.15, .45), r.uniform(.08, .3)
            x, y = r.gauss(0, .06) * w, r.gauss(0, .03) * min(w, 6)     # nobody hits the middle, and long bars aren't level
            bar = np.array([[0, 0], [w * .5, y * .5 + r.gauss(0, .02)], [w, y]])
            return self.pack(self.put(a, (w - a[1] * k) / 2 + x, -gap - a[3] * k, k) + [dense(bar)] + self.put(b, (w - b[1] * k) / 2, low + b[2] * k, k))
        if q < .72:                                 # a root
            a = self.sum(deep - 1, 2)
            t, b, w = -a[2] - r.uniform(.06, .3), a[3] + r.uniform(-.1, .15), a[1] + r.choice((0, 0, r.uniform(-.25, .5), r.uniform(.5, 2)))
            end = t + r.gauss(0, .05)
            hook = [(0, .05), (.1, 0), (.22, b), (.38, t)]
            if r.random() < .4:                     # its top is a stroke of its own
                x = .38 + r.uniform(-.06, .12)
                g = [dense(np.array(hook), .15, 14), dense(np.array([(x, t + r.gauss(0, .04)), (.48 + w, end)]), .15, 14)]
            else:
                g = [dense(np.array(hook + [(.48 + w, end)]), .15, 14)]
            return self.pack(g + self.put(a, .42, 0, 1))
        if q < .84:                                 # sum, integral, limit
            big = r.choice(('sum', 'int', 'int', 'lim'))
            if big == 'sum':
                g = self.pack([dense(np.array([(.55, -.5), (0, -.55), (.32, 0), (0, .55), (.58, .5)]), .2)])
            elif big == 'int':
                g = self.pack([dense(np.array([(.42, -.6), (.32, -.7), (.24, -.5), (.18, .5), (.1, .7), (0, .6)]), .2)])
            else:
                g = self.beside([self.letter_(c) for c in 'lim'])
            st = list(g[0])
            for up in ((True, False) if big != 'lim' else (False,)):
                if r.random() < .7:
                    b = self.beside([self.term(0) for _ in range(r.choice((1, 2, 3)))])
                    k = r.uniform(.4, .6)
                    x = (g[1] - b[1] * k) / 2 if big != 'int' else g[1] + .02
                    st += self.put(b, x, -g[2] - .08 - b[3] * k if up else g[3] + .08 + b[2] * k, k)
            s = self.pack(st)
            return self.beside([s, self.term(deep - 1)])
        if q < .94:                                 # brackets
            a = self.sum(deep - 1, 3)
            l, rr = r.choice(('()', '()', '[]', '||', '{}'))
            k = max(1, (a[2] + a[3]) / .9)
            m = (a[3] - a[2]) / 2
            tall = lambda c: self.pack([s * [1, k] + [0, m] for s in self.sign(c)[0]])
            return self.beside([tall(l), a, tall(rr)])
        n, m = r.randint(2, 3), r.randint(1, 3)    # a matrix
        cells = [[self.term(0) for _ in range(m)] for _ in range(n)]
        cw = max(c[1] for row in cells for c in row) + r.uniform(.3, .8)
        ch = r.uniform(.8, 1.1)
        st = [s for i, row in enumerate(cells) for j, c in enumerate(row) for s in self.put(c, .3 + j * cw, (i - (n - 1) / 2) * ch, .8)]
        h = n * ch / 2
        for x, d in ((.15, -1), (.3 + m * cw, 1)):
            st.append(dense(np.array([(x - d * .12, -h), (x, -h * .9), (x, h * .9), (x - d * .12, h)]), .25))
        return self.pack(st)

    def letter_(self, c):
        g, w = self.h.letter(c)
        return self.pack([s + [0, -.42] for s in g]) if g else self.sign('-')

    def sum(self, deep, most):
        r = self.r
        p = [self.term(deep)]
        for _ in range(r.randint(0, most - 1)):
            if r.random() < .7:
                p.append(self.sign(r.choice('+--.')))
            p.append(self.term(deep))
        return self.beside(p)

    def make(self, S, deep=None):
        r = self.r
        deep = r.choice((0, 1, 1, 2, 2)) if deep is None else deep
        p = [self.sum(deep, r.choice((1, 2, 3)))]
        for _ in range(r.choice((0, 1, 1, 1, 2))):
            p += [self.sign(r.choice(('=', '=', '=', '=', 'to', '<', '>', '~'))), self.sum(deep, r.choice((1, 2, 3)))]
        g, w, u, d = self.beside(p)
        return [s * S for s in g], w * S, u * S, d * S


# ------------------------------------------------------------------------------------------------ pages


class Page:
    def __init__(self, r, letters, drawings):
        self.r, self.L, self.D = r, letters, drawings
        self.p, self.line, self.word, self.kind = [], [], [], []
        self.nl = self.nw = 0
        self.rects = []
        self.hand = Hand(r, letters)
        self.S = r.uniform(18, 60)

    def add(self, strokes, line, word, kind):
        for s in strokes:
            self.p.append(s)
            self.line.append(line)
            self.word.append(word)
            self.kind.append(kind)

    def text(self, width, x=0.0, y=0.0, hand=None, S=None, words=None, maths=.0, lead=None):
        """One line of writing as a list of (strokes, word, kind) from (x, y) on, and its width"""
        r, h = self.r, hand or self.hand
        S = S or self.S
        out, left = [], x
        n = 0
        if lead:
            g, w = h.strokes(lead, S)
            out.append((g, self.nw, WRITING)); self.nw += 1
            x += w + S * min(1.7, h.space * r.uniform(.6, 2))
            out[-1] = ([s + [left, y] for s in g], out[-1][1], WRITING)
        while x - left < width and (words is None or n < words):
            n += 1
            if r.random() < maths:
                g, w, u, d = Formula(r, h).make(S * r.uniform(.7, 1), r.choice((0, 0, 1)))
                out.append(([s + [x, y + .42 * S] for s in g], self.nw, MATH))
                self.nw += 1
            else:
                sc = h.script if h.script != 'mix' else r.choice(('zh', 'latin'))
                zh = sc in ('zh', 'ko')
                k = min(r.randint(1, 7) if r.random() < .5 else r.randint(5, 20), max(1, int(width / S))) if sc == 'zh' else r.randint(1, 5) if sc == 'ko' else min(14, 1 + int(r.expovariate(.25)))
                g, w = h.strokes(h.word(sc, k), S)
                out.append(([s + [x, y] for s in g], self.nw, WRITING))
                glued = (h.script == 'mix' and r.random() < .7) or (h.script == 'zh' and r.random() < .5)
                if not glued:
                    self.nw += 1
                x += w + (0 if glued else h.space * S * max(.5, r.gauss(1, .25)))
                continue
            x += w + h.space * S * max(.5, r.gauss(1, .25))
        self.nw += 1
        return out, x - left

    def block(self, kind=None):
        """Something that stands by itself: [(strokes, line, word, kind)]"""
        r, S, h = self.r, self.S, self.hand
        kind = kind or r.choices(('para', 'list', 'head', 'math', 'note', 'drawing', 'diagram', 'table', 'axes', 'big'), (44, 9, 8, 14, 7, 7, 5, 4, 3, 2))[0]
        out = []

        def line(parts, l=None):
            if l is None:
                l = self.nl; self.nl += 1
            for g, w, k in parts:
                for s in g:
                    out.append((s, l, w, k))
            return l

        if kind in ('para', 'list', 'note', 'head', 'big'):
            if kind == 'note':
                S *= r.uniform(.45, .85)
            if kind in ('head', 'big'):
                S *= r.uniform(1.15, 2.2)
            hand = h if r.random() < .93 else Hand(r, self.L, None if r.random() < .5 else h.script)
            width = S * (r.uniform(3, 9) if kind == 'note' else r.uniform(4, 14) if kind == 'head' else r.uniform(5, 26))
            n = 1 if kind in ('head', 'big') else r.randint(1, 4) if kind == 'note' else r.choice((1, 2, 3, 4, 5, 6, 8, 10, 14, 20))
            pitch = S * hand.pitch * (1.1 if hand.script in ('zh', 'mix', 'ko') else 1)
            maths = r.choice((0, 0, 0, .1, .3)) if kind == 'para' else 0
            y = 0
            start = r.choice((0, 0, r.uniform(-2, 2)))       # the first line further in or out
            drift = r.gauss(0, .15) * S
            for i in range(n):
                if r.random() < .05:
                    y += pitch * r.uniform(.3, 1.2)
                lead = None
                if kind == 'list' and r.random() < .8:
                    lead = [str(i + 1), '.'] if r.random() < .5 else [r.choice(('-', '.', '*', 'o'))]
                w = width * (1 if i < n - 1 else r.uniform(.15, 1)) * r.uniform(.8, 1.05)
                x = (start * S if i == 0 else 0) + drift * i + r.gauss(0, .12) * S
                parts, got = self.text(w, x, y, hand, S, maths=maths, lead=lead)
                l = line(parts)
                tall = max([0] + [.42 * S + y - min(s[:, 1].min() for s in g) for g, _, k in parts if k == MATH and g])
                if r.random() < .05 and len(parts) > 2:       # something squeezed in above
                    S2 = S * r.uniform(.45, .7)
                    small, _ = self.text(S2 * r.uniform(1, 5), x + got * r.uniform(.1, .8), y - S2 * r.uniform(.85, 1.1), hand, S2, words=r.randint(1, 2))
                    line(small)
                    if r.random() < .5:
                        q = x + got * r.uniform(.1, .8)
                        out.append((np.array([[q, y + .85 * S], [q + .12 * S, y + .55 * S], [q + .24 * S, y + .85 * S]]), self.nl, -1, RULING)); self.nl += 1
                self.marks(parts, S, out, kind)
                y += pitch * max(.9, r.gauss(1, .05)) + max(0, tall - .6 * S) * .9
        elif kind == 'math':
            y, n = 0, r.choice((1, 1, 2, 3, 4, 5))
            for i in range(n):
                if r.random() < .15:                         # words above it
                    parts, _ = self.text(S * r.uniform(2, 12), r.uniform(0, 3) * S, y, words=r.choice((1, 1, 2, 3, None)))
                    line(parts)
                    y += S * r.uniform(1, 1.5)
                g, w, u, d = Formula(r, h).make(S)
                if w > 30 * S:
                    continue
                y += u
                x = r.uniform(0, 4) * S if r.random() < .4 else 0
                l = self.nl; self.nl += 1
                for s in g:
                    out.append((s + [x, y], l, self.nw, MATH))
                self.nw += 1
                if r.random() < .12:                         # a number or a word beside it
                    parts, _ = self.text(S * 2, x + w + S * r.uniform(.5, 1.7), y - .42 * S, words=1)
                    line(parts, l)
                y += d + S * r.uniform(.15, .8)
            if r.random() < .15 and out:
                self.frame([s for s, *_ in out], S, out)
        elif kind == 'drawing':
            w = S * r.uniform(2, 14)
            self.picture(out, 0, 0, w, w * r.uniform(.5, 1.4))
            if r.random() < .5:
                for _ in range(r.randint(1, 4)):             # names beside or in it
                    S2 = S * r.uniform(.5, 1)
                    parts, _ = self.text(S2 * 4, r.uniform(-.3, 1.05) * w, r.uniform(-.2, 1.1) * w, S=S2, words=r.choice((1, 1, 2)), maths=.1)
                    line(parts)
        elif kind == 'diagram':
            n, gx, gy = r.randint(2, 6), S * r.uniform(5, 9), S * r.uniform(2.2, 4.5)
            cols = r.randint(1, 3)
            l = self.nl; self.nl += 1
            for i in range(n):
                x, y = (i % cols) * gx * 1.25, i // cols * gy
                parts, w = self.text(gx * .6, x, y, S=S * .8, words=r.choice((1, 1, 2)))
                line(parts)
                b = S * r.uniform(.2, .5)
                out.extend((s, l, -1, DRAWING) for s in self.shape(r.choice(('box', 'box', 'oval')), x - b, y - b * .8, w + b * 1.6, .9 * S + b * 1.5))
                if i:
                    a = np.array([((i - 1) % cols * gx * 1.25 + w * .5, (i - 1) // cols * gy + S), (x + w * .5, y - b)], float)
                    out.extend((s, l, -1, DRAWING) for s in self.arrow(a[0], a[1], S * .3))
        elif kind == 'table':
            n, m = r.randint(2, 6), r.randint(2, 5)
            cw, ch = S * r.uniform(3, 7), S * r.uniform(1.25, 2)
            l = self.nl; self.nl += 1
            lines = r.random() < .8
            for i in range(n):
                for j in range(m):
                    if r.random() < .9:
                        parts, _ = self.text(cw * .55, j * cw + S * .3, i * ch, S=S * .85, words=r.choice((1, 1, 2)) if cw > 4 * S else 1, maths=.05)
                        line(parts)
            if lines:
                shake = lambda a, b: dense(np.array([a, b], float) + [[r.gauss(0, .05) * S, r.gauss(0, .05) * S] for _ in range(2)], .5, 8)
                for i in range(0 if r.random() < .6 else 1, n + 1):
                    out.append((shake((-.1 * S, i * ch - .2 * S), (m * cw, i * ch - .2 * S)), l, -1, RULING))
                for j in range(0 if r.random() < .6 else 1, m + 1):
                    out.append((shake((j * cw, -.2 * S), (j * cw, n * ch - .2 * S)), l, -1, RULING))
        elif kind == 'axes':
            w, hh = S * r.uniform(5, 14), S * r.uniform(4, 9)
            l = self.nl; self.nl += 1
            g = self.arrow((0, hh), (w, hh), S * .3) + self.arrow((w * r.choice((0, .05, .5)), hh), (w * .05, 0), S * .3)
            for _ in range(r.randint(1, 3)):
                t = np.linspace(0, 1, 14)
                a, b, c = r.uniform(-1, 1), r.uniform(.5, 9), r.uniform(0, 6)
                v = .5 + .4 * np.sin(b * t + c) * a + (t - .5) * r.uniform(-.8, .8)
                g.append(np.c_[t * w * .95, hh * (1 - np.clip(v, .02, 1.05))])
            for i in range(r.randint(0, 6)):
                g.append(np.array([[w * (i + 1) / 8, hh - .1 * S], [w * (i + 1) / 8, hh + .12 * S]]))
                if r.random() < .5:
                    parts, _ = self.text(1, w * (i + 1) / 8 - .2 * S, hh + .2 * S, S=S * .6, words=1)
                    line(parts)
            out.extend((s, l, -1, DRAWING) for s in g)
            for x, y in ((w + .2 * S, hh - .4 * S), (.3 * S, -.5 * S)):
                if r.random() < .7:
                    parts, _ = self.text(1, x, y, S=S * .8, words=1, maths=.3)
                    line(parts)
        # Its direction
        a = r.gauss(0, 1.5) if r.random() < .8 else r.uniform(-16, 16)
        bow = r.gauss(0, .004) / S if r.random() < .3 else 0
        c, s_ = math.cos(math.radians(a)), math.sin(math.radians(a))
        done = []
        for s, l, w, k in out:
            s = np.c_[s[:, 0], s[:, 1] + bow * s[:, 0] ** 2]
            done.append((np.c_[s[:, 0] * c - s[:, 1] * s_, s[:, 0] * s_ + s[:, 1] * c], l, w, k))
        return done

    # ---- lines that aren't writing
    def shape(self, what, x, y, w, h):
        r = self.r
        j = lambda: r.gauss(0, .02) * (w + h)
        if what == 'box':
            c = [(x + j(), y + j()), (x + w + j(), y + j()), (x + w + j(), y + h + j()), (x + j(), y + h + j()), (x + j(), y + j())]
            return [dense(np.array(c), (w + h) / 7, 14)] if r.random() < .5 else [dense(np.array(c[i:i + 2]), (w + h) / 7, 8) for i in range(4)]
        t = np.linspace(0, 2 * math.pi * r.uniform(.95, 1.1), 14) + r.uniform(0, 6)
        return [np.c_[x + w / 2 + w / 2 * 1.15 * np.cos(t), y + h / 2 + h / 2 * 1.2 * np.sin(t)]]

    def arrow(self, a, b, k):
        r = self.r
        a, b = np.array(a, float), np.array(b, float)
        d = b - a
        n = max(np.hypot(*d), 1e-6)
        d, o = d / n, np.array([-d[1], d[0]]) / n
        mid = (a + b) / 2 + o * r.gauss(0, .06) * n
        body = dense(np.array([a, mid, b]), n / 8, 10)
        tip = np.array([b - d * k + o * k * .6, b, b - d * k - o * k * .6])
        return [np.vstack([body, tip])] if r.random() < .3 else [body, tip]

    def picture(self, out, x, y, w, h):
        r = self.r
        l = self.nl; self.nl += 1
        g = r.choice(self.D[r.choice(sorted(self.D))])
        a = np.concatenate(g)
        lo, hi = a.min(0), a.max(0)
        k = np.array([w, h]) / np.maximum(hi - lo, 1)
        if r.random() < .8:
            k[:] = k.min()
        out.extend((dense((s - lo) * k + [x, y], w / 12), l, -1, DRAWING) for s in g)
        if r.random() < .15:                                # shading
            n = r.randint(4, 20)
            for i in range(n):
                u = x + w * i / n * .6
                out.append((np.array([[u, y + h * .7], [u + w * .15, y + h * .45]]), l, -1, DRAWING))

    def frame(self, ink, S, out):
        a = np.concatenate(ink)
        lo, hi = a.min(0) - S * self.r.uniform(.1, .4), a.max(0) + S * self.r.uniform(.1, .4)
        l = self.nl; self.nl += 1
        out.extend((s, l, -1, RULING) for s in self.shape(self.r.choice(('box', 'box', 'oval')), *lo, *(hi - lo)))

    def marks(self, parts, S, out, kind):
        """Underlines, frames and crossings-out of a line or some of its words"""
        r = self.r
        if r.random() > (.5 if kind == 'head' else .09):
            return
        i = r.randrange(len(parts))
        some = parts if r.random() < .4 else parts[i:i + r.randint(1, 3)]
        ink = [s for g, *_ in some for s in g]
        if not ink:
            return
        a = np.concatenate(ink)
        (x0, y0), (x1, y1) = a.min(0), a.max(0)
        q = r.random()
        line = lambda y: dense(np.array([[x0 - .1 * S, y + r.gauss(0, .06) * S], [(x0 + x1) / 2, y + r.gauss(0, .05) * S], [x1 + .1 * S, y + r.gauss(0, .06) * S]]), S, 12)
        if q < .62:
            for k in range(r.choice((1, 1, 1, 2))):
                out.append((line(y1 + S * (r.uniform(.03, .22) + .13 * k)), self.nl, -1, RULING)); self.nl += 1
        elif q < .8:
            self.frame(ink, S, out)
        elif q < .93:
            out.append((line((y0 + y1) / 2), self.nl, -1, RULING)); self.nl += 1
        else:
            t = np.linspace(0, 1, 14)
            out.append((np.c_[x0 + (x1 - x0) * t, (y0 + y1) / 2 + (y1 - y0) * .35 * np.where(np.arange(14) % 2, 1, -1)], self.nl, -1, RULING)); self.nl += 1

    def place(self, block):
        """Where there is room: below, beside, or anywhere"""
        r, S = self.r, self.S
        if not block:
            return
        a = np.concatenate([s for s, *_ in block])
        lo, hi = a.min(0), a.max(0)
        w, h = hi - lo
        spot = None
        for _ in range(14):
            q = r.random()
            if not self.rects:
                x, y = r.uniform(0, 3) * S, 0
            elif q < .5:
                b = self.rects[-1]
                x, y = b[0] + r.choice((0, 0, r.uniform(-3, 6))) * S, b[3] + r.uniform(.25, 2.5) * S
            elif q < .85:
                b = r.choice(self.rects)
                x, y = b[2] + r.uniform(1.4, 5) * S, b[1] + r.choice((0, r.uniform(-1, 4))) * S
            else:
                b = r.choice(self.rects)
                x, y = b[0] - w - r.uniform(1.4, 4) * S, b[1] + r.uniform(0, 3) * S
            m = 1.35 * S
            if all(x > b[2] + m or x + w < b[0] - m or y > b[3] + .12 * S or y + h < b[1] - .12 * S for b in self.rects):
                spot = np.array([x, y])
                break
        if spot is None:
            b = max(self.rects, key=lambda b: b[3])
            spot = np.array([b[0], b[3] + .5 * S])
        self.rects.append((spot[0], spot[1], spot[0] + w, spot[1] + h))
        for s, l, wd, k in block:
            self.add([s - lo + spot], l, wd, k)

    def order(self):
        """When each stroke was written. Mostly as made; sometimes late, pasted, shuffled or unknown"""
        r, n = self.r, len(self.p)
        o = np.arange(n, dtype=float)
        q = r.random()
        if q < .3:                                          # dots and corrections later
            late = np.array([r.random() < .05 for _ in range(n)])
            o[late] = n + np.array([r.random() for _ in range(int(late.sum()))]) * n
        elif q < .4:                                        # parts in any order, as from a paste or another tile
            cut = sorted({0, *(r.randrange(n) for _ in range(r.randint(1, 8)))})
            for a, b in zip(cut, cut[1:] + [n]):
                o[a:b] = r.random() * 1000 + np.arange(b - a) * 1e-4
        elif q < .5:
            o = np.array([r.random() for _ in range(n)])
        elif q < .54:
            o = o[::-1].copy()
        elif q < .6:                                        # no time at all, then only the place is left
            c = np.array([s.mean(0) for s in self.p])
            o = c[:, r.randrange(2)].copy()
        return o

    def cuts(self):
        """What the eraser leaves"""
        r = self.r
        if r.random() > .12:
            return
        for i in range(len(self.p)):
            s = self.p[i]
            if len(s) > 5 and r.random() < .1:
                k = r.randrange(2, len(s) - 2)
                self.p[i] = s[:k]
                if r.random() < .8:
                    self.add([s[k + 1:] if len(s) > k + 2 else s[k:]], self.line[i], self.word[i], self.kind[i])


def make(r, letters, drawings):
    p = Page(r, letters, drawings)
    for _ in range(r.choice((1, 2, 2, 3, 3, 4, 5, 7))):
        p.place(p.block())
        if len(p.p) > 800:
            break
    p.cuts()
    if len(p.p) < 4:
        return None
    o = p.order()
    return p, o


def drawings():
    D = {}
    for f in sorted(glob.glob(DATA + '/qd/*.nd')):
        rows = open(f, encoding='utf8', errors='ignore').read().split('\n')[:-1]
        D[os.path.basename(f)] = [[np.array(s[:2], float).T for s in json.loads(l)['drawing']] for l in rows[:700]]
    return D


def main():
    global DATA
    import time
    DATA, out, part, seconds = sys.argv[1], sys.argv[2], int(sys.argv[3]), float(sys.argv[4])
    L, D = Letters(), drawings()
    r = random.Random(10000 + part)
    P, F, O, LINE, WORD, KIND, PAGE = [], [0], [], [], [], [], [0]
    t = time.time()
    while time.time() - t < seconds:
        m = make(r, L, D)
        if not m:
            continue
        p, o = m
        for s in p.p[:1500]:
            P.append(s.astype(np.float32)); F.append(F[-1] + len(s))
        n = min(1500, len(p.p))
        O.append(o[:n]); LINE += p.line[:n]; WORD += p.word[:n]; KIND += p.kind[:n]; PAGE.append(PAGE[-1] + n)
    np.savez(out, xy=np.concatenate(P), start=np.array(F), order=np.concatenate(O), line=np.array(LINE, np.int32), word=np.array(WORD, np.int32), kind=np.array(KIND, np.int8), page=np.array(PAGE))
    print(part, len(PAGE) - 1, 'pages', len(LINE), 'strokes', flush=True)


if __name__ == '__main__':
    main()
