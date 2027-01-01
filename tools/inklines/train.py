"""Trains the line finder.

    train.py <folder with pages> <out.bin> <seconds> [start from .pt]

The neighbours and what is told about them come from the app's own code (build.sh), so they can't differ.
"""
import glob, math, os, queue, random, sys, threading, time
import numpy as np
import torch, torch.nn as nn, torch.nn.functional as F
from inklines import EV, NV, Pages, features, find, load, test

D, M, HEADS, LAYERS = 48, 32, 4, 4
EAR = 32        # so many of the M each head listens to (all as in InkLines.cpp)
ROOM = 9216     # strokes in each step


class Layer(nn.Module):
    def __init__(s):
        super().__init__()
        s.norm = nn.LayerNorm(D)
        s.self_ = nn.Linear(D, M, bias=False)
        s.other = nn.Linear(D, M, bias=False)
        s.edge, s.bias = nn.Parameter(torch.ones(M)), nn.Parameter(torch.zeros(M))
        s.up = nn.Linear(D + M + HEADS * EAR, 64)
        s.down = nn.Linear(64, D)
        nn.init.zeros_(s.down.weight); nn.init.zeros_(s.down.bias)

    def forward(s, h, e, N, mask):
        x = s.norm(h)
        m = F.relu(s.self_(x)[:, None] + s.other(x).float()[N] + s.edge * e + s.bias) * mask
        q = (m[..., :HEADS] ** 2 + .001) * mask
        n = mask.sum(1).clamp(min=1)
        mean = m.sum(1) / n
        q = q / q.sum(1, keepdim=True).clamp(min=1e-9)
        if EAR == M:
            a = torch.einsum('nkh,nkc->nhc', q, m).flatten(1)
        else:
            ears = torch.stack([m[..., a * EAR % M:a * EAR % M + EAR] for a in range(HEADS)], 2)
            a = torch.einsum('nkh,nkhc->nhc', q, ears).flatten(1)
        return h + s.down(F.relu(s.up(torch.cat([x, mean, a], 1))))


class Net(nn.Module):
    def __init__(s):
        super().__init__()
        s.a, s.b, s.e = nn.Linear(NV, D), nn.Linear(D, D), nn.Linear(EV, M)
        s.layers = nn.ModuleList(Layer() for _ in range(LAYERS))
        s.norm = nn.LayerNorm(D)
        s.self_, s.other = nn.Linear(D, M, bias=False), nn.Linear(D, M, bias=False)
        s.pair, s.bias = nn.Parameter(torch.ones(M)), nn.Parameter(torch.zeros(M))
        s.out = nn.Linear(M, 2)
        s.ka, s.kb = nn.Linear(D, M), nn.Linear(M, 16)

    def forward(s, f, e, N, mask):
        h, e = s.b(F.relu(s.a(f))), F.relu(s.e(e))
        for l in s.layers:
            h = l(h, e, N, mask)
        x = s.norm(h)
        m = F.relu(s.self_(x)[:, None] + s.other(x).float()[N] + s.pair * e + s.bias)
        return s.out(m), s.kb(F.relu(s.ka(x)))[:, :4]

    def write(s, path):
        """In the order of Model::Weights, as halves"""
        v = []
        mat = lambda l, bias=True: v.extend([l.weight.T.flatten()] + ([l.bias] if bias else []))
        nrm = lambda l: v.extend([l.weight, l.bias])
        mat(s.a); mat(s.b); mat(s.e)
        for l in s.layers:
            nrm(l.norm); mat(l.self_, False); mat(l.other, False); v.extend([l.edge, l.bias]); mat(l.up); mat(l.down)
        nrm(s.norm); mat(s.self_, False); mat(s.other, False); v.extend([s.pair, s.bias, s.out.weight.flatten(), s.out.bias]); mat(s.ka); mat(s.kb)
        a = torch.cat([x.detach().cpu().float() for x in v]).numpy()
        open(path, 'wb').write(b'InkLines1'.ljust(16, b'\0') + a.astype('<f2').tobytes())


def sample(pages, r):
    """A page, a little different each time"""
    xy, st, o, l, w, k, row = pages[r.randrange(len(pages))]
    xy = xy.copy()
    if r.random() < .12:
        xy[:, 0] *= -1                                      # from right to left
    u = r.random()
    if u < .6:
        a = math.radians(r.gauss(0, 3) if u > .15 else r.uniform(-40, 40))
        c, s_ = math.cos(a), math.sin(a)
        xy = xy @ np.array([[c, s_], [-s_, c]])
    xy = np.ascontiguousarray(xy * [r.uniform(.85, 1.18), 1] + r.uniform(0, 1e4))
    if r.random() < .15:
        o = np.array([r.random() for _ in range(len(o))])
    f, t, e = features(xy, st, o)
    return f, t, e, l, w, k, row


def main():
    _, folder, out, seconds = sys.argv[:4]
    seconds = float(seconds)
    files = sorted(glob.glob(folder + '/p*.npz'))
    V = Pages(files[:1])
    # Made-up pages, real layouts with other letters, real ink, and how often each
    kinds = [(Pages(f), often) for f, often in ((files[1:], .5), (glob.glob(folder + '/layout*.npz'), .3), (glob.glob(folder + '/ink*.npz'), .2)) if f]
    T = [k for k, _ in kinds]
    dev = 'cuda' if torch.cuda.is_available() else 'cpu'
    net = Net().to(dev)
    if len(sys.argv) > 4:
        net.load_state_dict(torch.load(sys.argv[4]))
    print(dev, [len(t) for t in T], 'pages,', sum(p.numel() for p in net.parameters()), 'weights', flush=True)
    Q = queue.Queue(24)

    def feed(seed):
        r = random.Random(seed)
        page = None
        while True:
            # As many pages as there is room for. Always the same size, so the steps can be compiled
            c, n = [[] for _ in range(8)], 0
            while True:
                page = page or sample(r.choices(T, [o for _, o in kinds])[0], r)
                f, t, e, l, w, k, row = page
                if n + len(f) > ROOM:
                    page = None if len(f) > ROOM else page
                    if n:
                        break
                    continue
                page = None
                c[0].append(f); c[1].append(e); c[2].append(np.where(t < 0, 0, t) + n); c[3].append(t >= 0)
                c[4].append(l + (n << 8)); c[5].append(np.where(w < 0, -1, w + (n << 8))); c[6].append(k); c[7].append(row + (n << 8))
                n += len(f)
            full = []
            for x, nothing in zip(c, (0, 0, 0, False, -1, -1, -1, -1)):
                x = np.concatenate(x)
                all_ = np.full((ROOM,) + x.shape[1:], nothing, x.dtype)
                all_[:n] = x
                full.append(torch.from_numpy(all_).pin_memory() if dev == 'cuda' else torch.from_numpy(all_))
            Q.put(full)
    for i in range(int(os.environ.get('FEEDERS', 8))):
        threading.Thread(target=feed, args=(time.time_ns() % 1000000 + i,), daemon=True).start()

    opt = torch.optim.AdamW(net.parameters(), 3e-3, weight_decay=.01, betas=(.9, .98), fused=dev == 'cuda')
    fast = torch.compile(net) if dev == 'cuda' else net     # needs a C compiler; without one, leave it out
    ema = {k: v.detach().clone() for k, v in net.state_dict().items()}
    t0, it, tot = time.time(), 0, np.zeros(3)
    while time.time() - t0 < seconds:
        part = (time.time() - t0) / seconds
        for g in opt.param_groups:
            g['lr'] = (3e-3 if len(sys.argv) <= 4 else 1e-3) * min(1, (it + 1) / 400) * max(.01, .5 + .5 * math.cos(math.pi * part))
        f, e, N, mask, l, w, k, row = [x.to(dev, non_blocking=True) for x in Q.get()]
        N, k = N.long(), k.long()
        N = torch.where(mask, N, torch.arange(ROOM, device=dev)[:, None])     # adding much to one place is slow
        with torch.autocast(dev, torch.bfloat16, enabled=dev == 'cuda'):
            p, kind = fast(f, e, N, mask[..., None].float())
        p, kind = p.float(), kind.float()
        same = (l[N] == l[:, None]).float()
        mask = mask & (k[:, None] >= 0) & (k[N] >= 0)           # nobody knows what these are
        mask = mask & ((same > 0) | (row[N] != row[:, None]))   # one line or two, both are fine
        a = F.binary_cross_entropy_with_logits(p[..., 0], same, reduction='none')
        # A pair that is wrong joins or tears a line, so the hard ones count more
        hard = (1 - torch.exp(-a.detach())) * 2 + .5
        loss = (a * hard * mask).sum() / mask.sum()
        inw = mask & (w[:, None] >= 0) & (w[N] >= 0) & (same > 0)
        b = (F.binary_cross_entropy_with_logits(p[..., 1], (w[N] == w[:, None]).float(), reduction='none') * inw).sum() / inw.sum().clamp(min=1)
        c = F.cross_entropy(kind, k, ignore_index=-1)
        opt.zero_grad()
        (loss + .3 * b + .3 * c).backward()
        nn.utils.clip_grad_norm_(net.parameters(), 1)
        opt.step()
        it += 1
        with torch.no_grad():
            q = min(.999, it / (it + 50))
            torch._foreach_lerp_(list(ema.values()), list(net.state_dict().values()), 1 - q)
        if it % 50 == 0:
            tot += [loss.item(), b.item(), c.item()]
        if it % 1000 == 0:
            print('%6d  %4.0f s  line %.4f  word %.4f  kind %.4f  waiting %d' % (it, time.time() - t0, *(tot / 20), Q.qsize()), flush=True)
            tot[:] = 0
    net.load_state_dict(ema)
    net.write(out)
    torch.save(net.cpu().state_dict(), out.replace('.bin', '.pt'))
    # The app's code has to think the same as the one here
    load(out)
    xy, st, o, *_ = V[0]
    f, t, e = (torch.from_numpy(x) for x in features(xy, st, o))
    with torch.no_grad():
        p, kd = net(f, e, t.clamp(min=0).long(), (t >= 0)[..., None].float())
    print(os.path.getsize(out) // 1000, 'kB,', it, 'steps; kinds as in the app:', float((kd.argmax(1).numpy() == find(xy, st, o)[1]).mean()))
    test(V, 'same maker, new pages')


if __name__ == '__main__':
    main()
