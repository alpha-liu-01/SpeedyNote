#!/usr/bin/env python3
"""pairs.py <folder with sub/ and wiki/> <out file> <pairs> : how often a Chinese sign is followed by another (README.md)

sub/zh.txt, sub/zh_tw.txt   "word count" in each line: FrequencyWords, from film subtitles
wiki/zh*.parquet            Wikipedia (pyarrow is needed). All processors count, one each for a group of rows

The file, all numbers little endian. "Rare" is a byte: the natural logarithm of its share, times -4
  "SNP1", uint32 signs, uint32 pairs
  signs    each a uint16, sorted; then for each a uint32: where its pairs begin; then a byte each: how rare it is
  pairs    for each sign those that may follow: uint16 each, sorted; then a byte each: how rare that is after it
"""
import sys, re, glob, math, struct, collections
from multiprocessing import Pool

RUN = re.compile('[\u3400-\u9fff]+')
SUBTITLES = 0.8  # their share in the mixture

def count(job):
    import pyarrow.parquet as parquet
    name, group = job
    signs, pairs = collections.Counter(), collections.Counter()
    for text in parquet.ParquetFile(name).read_row_group(group, ['text'])['text'].to_pylist():
        for run in RUN.findall(text):
            signs.update(run)
            pairs.update(map(''.join, zip(run, run[1:])))
    return signs, collections.Counter({k: n for k, n in pairs.items() if n > 1})

if __name__ == '__main__':
    import pyarrow.parquet as parquet
    folder, out, most = sys.argv[1], sys.argv[2], int(sys.argv[3])
    jobs = [(f, g) for f in sorted(glob.glob(f'{folder}/wiki/zh*.parquet')) for g in range(parquet.ParquetFile(f).num_row_groups)]
    signs, pairs = collections.Counter(), collections.Counter()
    with Pool(12) as pool:
        for s, p in pool.imap_unordered(count, jobs, 4):
            signs.update(s); pairs.update(p)
    s2, p2 = collections.Counter(), collections.Counter()
    for name in ('zh', 'zh_tw'):
        for line in open(f'{folder}/sub/{name}.txt', encoding='utf8'):
            word, n = line.rsplit(' ', 1)
            if RUN.fullmatch(word):
                for c in word: s2[c] += int(n)
                for a, b in zip(word, word[1:]): p2[a + b] += int(n)
    k = SUBTITLES / (1 - SUBTITLES) * sum(signs.values()) / sum(s2.values())
    for c, n in s2.items(): signs[c] += n * k
    for c, n in p2.items(): pairs[c] += n * k
    rows = collections.defaultdict(list)
    for pair in sorted(sorted(pairs, key=lambda p: (-pairs[p], p))[:most]): rows[pair[0]].append(pair[1])
    every = sorted(set(c for c, _ in signs.most_common(9000)) | set(rows)); all_ = sum(signs.values())
    rare = lambda share: max(0, min(255, round(-4 * math.log(share))))
    begins, second, how = [], [], []
    for a in every:
        begins.append(len(second)); whole = sum(pairs[a + b] for b in rows[a])
        second += rows[a]; how += [rare(pairs[a + b] / whole) for b in rows[a]]
    with open(out, 'wb') as f:
        f.write(b'SNP1' + struct.pack('<2I', len(every), len(second)) + struct.pack(f'<{len(every)}H', *map(ord, every)) + struct.pack(f'<{len(every)}I', *begins)
                + bytes(rare(signs[a] / all_) for a in every) + struct.pack(f'<{len(second)}H', *map(ord, second)) + bytes(how))
    print(len(every), 'signs', len(second), 'pairs')
