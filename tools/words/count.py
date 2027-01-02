#!/usr/bin/env python3
"""count.py <folder with wiki/> <language> <part> <of> : counts the words of wiki/<language>.parquet -> wiki/<language>.<part>
(pyarrow is needed. Several parts can run side by side)"""
import sys, re, collections
import pyarrow.parquet as parquet

folder, language, part, of = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
file = parquet.ParquetFile(f'{folder}/wiki/{language}.parquet')
word = re.compile(r"[^\W\d_]+(?:['’][^\W\d_]+)*")
often, articles = collections.Counter(), collections.Counter()
for group in range(part, file.num_row_groups, of):
    for text in file.read_row_group(group, ['text'])['text'].to_pylist():
        found = [w.replace('’', "'").lower() for w in word.findall(text)]
        often.update(found)
        articles.update(set(found))
with open(f'{folder}/wiki/{language}.{part}', 'w', encoding='utf8') as out:
    for w, n in often.items():
        if n > 1 and len(w) < 32:
            out.write(f'{w}\t{n}\t{articles[w]}\n')
