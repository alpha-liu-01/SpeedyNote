#!/usr/bin/env python3
"""make.py <folder with sub/ and wiki/> <out folder> <language>:<words>... : word lists for reading handwriting (README.md)

sub/<language>.txt      "word count" in each line: FrequencyWords, from film subtitles
wiki/<language>.<n>     "word, count, in how many articles", separated by tabs: count.py, from Wikipedia

A file, all numbers little endian:
  "SNW1", then four uint32: letters, edges, words, 0
  letters   uint16 each: the signs that words are made of, lower case, sorted
  edges     uint32 each: which letter (8 bits), is the last edge of its node (1), a word ends here (1), where its node
            begins (22). The first node is at 0. A node without edges is 0, as nothing leads back to the first one.
            Nodes that are the same are there once.
  words     a byte each, in the order in which one meets them: how rare it is, in steps of 1/2 (natural logarithm of its share)
"""
import sys, glob, math, struct, collections

def words(folder, language, most):
    sub, wiki, pages = {}, collections.Counter(), collections.Counter()
    for line in open(f'{folder}/sub/{language}.txt', encoding='utf8'):
        word, n = line.rsplit(' ', 1)
        sub[word.replace('’', "'").lower()] = int(n)
    for name in glob.glob(f'{folder}/wiki/{language}.*[0-9]'):
        for line in open(name, encoding='utf8'):
            word, n, d = line.rstrip('\n').split('\t')
            wiki[word] += int(n); pages[word] += int(d)
    allSub, allWiki = sum(sub.values()), sum(wiki.values())
    share = {}
    for word in set(sub) | set(wiki):
        bare = word.replace("'", '')
        if not bare.isalpha() or len(word) > 30 or not all(ord(c) < 0x250 or c == "'" for c in word):
            continue
        s, w, d = sub.get(word, 0), wiki.get(word, 0), pages.get(word, 0)
        # in only one of the two: often a name or a misspelling
        if not (s >= 3 and d >= 3 or s >= 300 or d >= 25):
            continue
        # one letter repeated, single letters that are no word
        if len(word) == 1 and s / allSub < 2e-4 or len(word) > 2 and len(set(word)) == 1:
            continue
        share[word] = (s / allSub + w / allWiki) / 2
    best = sorted(share, key=lambda w: (-share[w], w))[:most]
    return {w: share[w] for w in best}

class Node:
    __slots__ = ('edges', 'ends', 'at')
    def __init__(self): self.edges, self.ends, self.at = {}, False, None
    def key(self): return self.ends, tuple((c, id(n)) for c, n in self.edges.items())

def graph(sortedWords):
    root, seen, open_, last = Node(), {}, [], ''
    def close(down):
        while len(open_) > down:
            parent, c, child = open_.pop()
            same = seen.setdefault(child.key(), child)
            parent.edges[c] = same
    for word in sortedWords:
        k = 0
        while k < min(len(word), len(last)) and word[k] == last[k]: k += 1
        close(k)
        node = open_[-1][2] if open_ else root
        for c in word[k:]:
            new = Node(); node.edges[c] = new; open_.append((node, c, new)); node = new
        node.ends, last = True, word
    close(0)
    return root

def write(path, share):
    order = sorted(share); letters = sorted({c for w in order for c in w}); number = {c: i for i, c in enumerate(letters)}
    assert len(letters) < 256
    root = graph(order); nodes, edges, queue = [root], 0, [root]; root.at = 0
    while queue:
        node = queue.pop()
        if node is root: edges = len(root.edges)
        for c in sorted(node.edges):
            child = node.edges[c]
            if child.edges and child.at is None:
                child.at = edges; edges += len(child.edges); nodes.append(child); queue.append(child)
    assert edges < 1 << 22
    table = [0] * edges
    for node in nodes:
        for i, c in enumerate(sorted(node.edges)):
            child = node.edges[c]
            table[node.at + i] = number[c] | (i + 1 == len(node.edges)) << 8 | child.ends << 9 | (child.at or 0) << 10
    rare = bytes(min(255, round(-2 * math.log(share[w]))) for w in order)
    with open(path, 'wb') as f:
        f.write(b'SNW1' + struct.pack('<4I', len(letters), edges, len(order), 0) + struct.pack(f'<{len(letters)}H', *map(ord, letters))
                + struct.pack(f'<{edges}I', *table) + rare)
    return len(letters), edges, len(order)

if __name__ == '__main__':
    folder, out, *languages = sys.argv[1:]
    for language in languages:
        name, most = language.split(':')
        share = words(folder, name, int(most)); print(name, *write(f'{out}/{name}.words', share), sorted(share, key=share.get)[:12], flush=True)
