# The line finder

`source/ocr/InkLines.cpp` decides which strokes of a page are one line of writing. It uses a small network (about 90,000 weights, 180 kB, `resources/ocr/inklines.bin`).
Here is everything needed to make that network again. It reads nothing: it only says which strokes belong together, and whether they are writing, math, rulings or drawings.

## Making it again

An NVIDIA card with 8 GB is enough. A C compiler, Python with `numpy`, `torch`, `Hershey-Fonts`, and for `notes.py` also `pyarrow`, `Pillow`, `scikit-image`.

```sh
bash get_data.sh data                       # about 1 GB, with checksums
bash build.sh .                             # the app's own code as a library, so that the training sees exactly what the app sees
for i in $(seq 0 11); do
  python maker.py data pages/p$i.npz $i 110 &                                                  # made-up pages
done; wait
for i in $(seq 0 11); do
  python notes.py ink data/gnhk/train0.parquet data/gnhk/train1.parquet pages/ink-$i.npz $i 12 &           # real notes, traced
done; wait
for i in $(seq 0 11); do
  python notes.py layout data data/gnhk/train0.parquet data/gnhk/train1.parquet pages/layout-$i.npz $i 12 10 &  # real places, other letters
done; wait
python train.py pages inklines.bin 2400     # seconds
```

Since January 2027 `maker.py` also makes long and uneven fraction bars and roots whose top is a stroke of its own. For that, the
network was trained on from where it was, with new made-up pages (`maker.py data pages/p$i.npz 50$i 110`, then `60$i`), and the mean of
both was taken:

```sh
python train.py pages a.bin 900 inklines.pt
python train.py pages b.bin 2000 a.pt
python mean.py inklines.bin a.pt b.pt
```

On made-up pages that none of them had seen, 94.5 % of the lines with formulas were found whole (93.5 % before), and 94.7 % of the others (94.5 %).

| | |
|---|---|
| `maker.py` | Pages made up of many hands: paragraphs, lists, columns, notes at the edge, formulas, tables, diagrams, drawings, underlines; corrections made later, pasted parts, no order at all |
| `notes.py` | Pages from photographs of real notes, where somebody marked each word and its line |
| `train.py` | The network and its training. At the end it checks that the app's code calculates the same |
| `inklines.py` | The app's code for Python. `test` says how many lines are found exactly |
| `mean.py` | The mean of several networks from the same training |
| `show.py`, `mistakes.py` | Pictures of pages, and of those with the most mistakes |
| `speed.cpp` | Time for a page, and for one more stroke, and the fingerprint |

Each stroke of a page has a line, a word, a kind and a row. Pieces of one row with a rather wide gap between them may be found as one line or as two: both can be read.

If the size of the network or what it is told changes, `InkLines.cpp` (`Weights`, the constants above it) and `train.py` have to change together.
After a new training, `speedynote --test-ink-lines` says the new fingerprint, which goes into `InkLinesTests.h`. It has to be the same on every processor.

## What it was trained with

None of this is in the repository or in the app, only the weights that came out.

| | From | Licence |
|---|---|---|
| UJI Pen Characters 2: letters of 60 people with a pen. 40 are used here, the other 20 only for testing | F. Prat, M. Castro, D. Llorens, A. Marzal, J. Vilar, UCI Machine Learning Repository, [10.24432/C5FG8S](https://doi.org/10.24432/C5FG8S) | CC BY 4.0 |
| GNHK: 687 pages of English notes from many countries. 515 are used here, the other 172 only for testing | A. W. C. Lee, J. Chung, M. Lee, [GoodNotes/GNHK-dataset](https://github.com/GoodNotes/GNHK-dataset) | CC BY 4.0 |
| Quick, Draw!: drawings of many people | Google, [quickdraw-dataset](https://github.com/googlecreativelab/quickdraw-dataset) | CC BY 4.0 |
| hanzi-writer-data: the strokes of Chinese characters, from Make Me a Hanzi and the Arphic fonts | [chanind/hanzi-writer-data](https://github.com/chanind/hanzi-writer-data) | Arphic Public License |
| The Hershey letters | Dr. A. V. Hershey, U. S. National Bureau of Standards; format by James Hurt, Cognition, Inc. | free with this notice |
