# Workstream O: OCR 2.0 (reliable without a grid, on every system)

> Part of the [2.0 rework docs](README.md). The engine overview is in
> [01_OVERVIEW.md §6](01_OVERVIEW.md#6-ocr-the-root-of-complaint-3).
> This workstream is **independent** of the rendering and UI work and can run in parallel.
>
> **State, January 2027:** a small network finds the lines (`ocr/InkLines`), on pages and across the tiles of a canvas
> (`ocr/InkReader`). The ink knows its text: it can be selected, copied, searched and corrected where it was written, there
> are no text boxes for it any more, and grid mode is gone. What is saved is in [FORMAT_V4.md](../FORMAT_V4.md#recognized-handwriting).
> One engine reads on every system, and it is part of the app: PP-OCRv6 small, run by ncnn (`ocr/LineReader`). The line is
> drawn for it from the strokes (`ocr/LinePicture`): straightened, and with its height taken from the small letters, so that an
> "o" stays smaller than an "O". It is never squashed; long lines are cut between words. ML Kit and ONNX Runtime are gone.
> Then lists of words in seven languages (`ocr/LineWords`, `tools/words`) choose between what the network takes for possible. That was O3
> below. It takes a fifth to three quarters off the wrong characters in those languages, and hardly any time.
> Windows Ink and Apple Vision are gone: on the same pages they made more mistakes (numbers in section 5).
> Handwriting is read by itself in all notebooks, unless somebody turns it off (`app/Ocr`): what was written and what can be seen
> first, the rest of the open notebook while nothing else happens and the battery isn't low. Korean, Cyrillic and Greek are
> files that are fetched when they are ticked (`app/AlsoRead`, `ocr/ReaderFiles`).
> A large model that can be fetched reads formulas and hard handwriting when asked. Ink can be tidied up or made into text (section 3).
> Sections 1, 2 and 4 describe how it was before and what was planned. How well it reads now is in section 5.

---

## 1. Why Linux is worse than Windows

There is no single bug. Windows and Linux run **different kinds of recognizer**:

| | Windows Ink | Linux (PaddleOCR via ONNX Runtime) |
|---|---|---|
| Input | Pen **trajectories** (online): order, direction and timing are known | **Rendered image** (offline): only the final shape survives |
| Training data | Handwriting | `PP-OCRv5_mobile_rec`: mostly printed and scene text, with some handwriting |
| Decoding | System language model and dictionary | **Greedy CTC with no lexicon or language model** (`PaddleOcrEngine_linux.cpp:520-598`) |
| Size | System component | 7.9 MB Latin model; one thread |

On top of the model mismatch, the **preprocessing loses information** (see
`ocr/OcrStrokeRasterizer.cpp`, `ocr/OcrLineGrouper.h`):

1. **Per-line height normalization by ink extent.** Every line is scaled so its ink
   fills 48 px. A line with no ascenders or descenders ("ace", "mono") gets stretched
   to full height, which destroys the size cue between o/O, c/C, s/S, x/X and between
   commas and apostrophes.
2. **Double resampling.** The strip is drawn at 60 px (48 + 2×6 padding), then
   squashed to 48 px with `IgnoreAspectRatio` (`PaddleOcrEngine_linux.cpp:475`). The
   effective ink height is about 38 px, and the aspect ratio is distorted.
3. **Constant 3 px pen** that ignores pressure and width, and **no deskew**
   (`OcrStrokeRasterizer.h:36`).
4. **Line grouping by bounding-box midpoint** with a 0.8 × median-height gap rule.
   Slanted lines, i-dots and tall strokes can split or merge lines.
5. **Very long lines get squashed** at the 4096 px strip cap.
6. **Japanese goes through the Chinese model.**

**On every system, one problem comes first: finding the lines.** Except on Windows, where the system does it, the strokes of a page
are cut into lines by the vertical middle of each stroke, with a limit made from the height of a *stroke*
(`ocr/OcrLineGrouper.h`, `groupStrokesIntoLines`). That fits Latin letters written in one go. A Chinese character has many flat
strokes, so the limit gets much smaller than the character: a dot on top or a stroke below can become a line of its own, and a
slanted line runs into the next. The grid mode is more reliable because the squares do this work. ML Kit reads one line
at a time and works better if it is told how high a line is and what stands before it. We tell it neither.

**First numbers** (2026-12-31, made-up pages, so only good for comparing): in ordinary English writing that isn't perfectly straight, the
Linux engine gets 1 % of the characters wrong if the lines are given by hand, and 74 % with the lines we find. In hasty Chinese it is 4 % and
82 %. So most mistakes come from the lines, not from the engine. On canvases it gets worse: every tile of 1024 px is read alone, which
cuts most long lines in two.

## 2. Strategy

Measure first, then fix the cheap things, then change the model only where the data
says to.

### O1: An evaluation harness (prerequisite)
- Collect a **handwriting eval set as SpeedyNote ink** (`.snb` pages plus ground-truth
  text per line): several writers, Latin, CJK and Cyrillic, cursive and print, small
  and large writing. The ink has timestamps, so the same set can evaluate *both*
  online and offline engines.
- A debug-build **benchmark runner** extends the existing `OcrGoldenTests` and
  `OcrRasterTests`. It reports **CER and WER per engine** and records latency. Run it
  with Windows Ink on Windows as the reference.
- Commit only data you are allowed to redistribute. Community-contributed samples
  need explicit consent and a license, such as CC0.

### O2: Preprocessing fixes, on the current model (cheap, could ship in 1.x)
- Normalize by **estimated x-height or median stroke height**, not ink extent. Keep the
  true relative size of each line and centre it on a baseline.
- Rasterize **directly at the model's input height** with the correct aspect ratio. No
  second resample.
- Make stroke width proportional to the scale; optionally modulate by pressure.
- **Deskew** each line by linear regression on stroke bottoms, before rasterizing.
- Improve line grouping with a **baseline-aware** clustering instead of midpoints.
  Merge diacritics and i/j dots into the nearest line.
- Split overlong lines at large horizontal gaps instead of squashing them.
- Gate each change on O1 CER. Keep only changes that improve it.

### O3: Decoding with a language model
- Replace greedy CTC with **CTC beam search plus a lexicon or n-gram LM** for Latin
  scripts, using a per-language word list. This is a small C++ addition with no new
  heavy dependencies; prefix beam search with a word-trie bonus is enough.
- For CJK, a character bigram LM helps less. Measure it before shipping.

### O4: Model upgrades, chosen by O1 numbers

| Candidate | Type | Notes |
|---|---|---|
| **PP-OCRv5 _server_ rec** | Offline, CTC | Its model card explicitly lists handwriting support. It is larger and slower but should still be fine for per-line background OCR. **Strong candidate for CJK**, and a drop-in since the ONNX pipeline already exists. Offer it as an optional download. |
| **PP-OCRv6 _small_ rec** (2026) | Offline, CTC | **First choice for O5** after the first tests: about the size and speed of today's model, better on fast writing, and one file for Chinese, English, Japanese and the Latin languages. Apache-2.0. Whether it runs on all systems through ncnn is tested first. |
| **PaddleOCR-VL-1.8** (Dec 2026), 0.9 billion parameters | Offline, vision-language | Tested on made-up pages: reads whole pages without our lines, and very fast writing much better than the small models. Shrunken to 900 MB it reads six lines in 0.15 s on an RTX 4060, 2.5 s on four PC cores and 37 s on a Tab S6 Lite, where PP-OCRv6 small takes 0.14 s a line. It gives no places for words, and leaves out words where lines touch. So not the only engine, but perhaps an extra that reads thoroughly when asked. Apache-2.0. |
| **TrOCR-small-handwritten** (Microsoft) | Offline, encoder-decoder | Trained on IAM (English handwriting). Community ONNX exports exist, including quantized ones; the quantized encoder is about 23 MB. Decoding is autoregressive, so it is slower per line. **Latin-only. Verify the weights' license before shipping.** |
| **Fine-tuned PP-OCR rec on rendered online ink** | Offline, CTC | The best long-term option. Render a permissively licensed online-ink dataset **through SpeedyNote's own rasterizer**, so train and inference preprocessing are identical, and fine-tune the mobile rec model. This needs a training pipeline (Python, out of tree) and dataset-license diligence: IAM-OnDB, for example, is **research-only** and must not be used for shipped weights. |
| A small **online** (stroke-sequence) model | Online, CTC | It would match Windows Ink's input type and could run on *every* platform. No mature open weights exist today; Google's InkFM was only announced. Revisit periodically. |

### O5: A portable engine everywhere
A good ONNX engine is worth more than Linux alone. It could also serve:
- **Android without Google Play Services**: F-Droid users, Chinese-market devices and
  Huawei, where ML Kit OCR is currently simply disabled.
- **HarmonyOS**, which has no OCR engine at all (Core Vision Kit is the alternative).
- **The Windows Qt5 and 32-bit build**, where Windows Ink is not built.

So keep the `RasterOcrEngine` base engine-agnostic, and make `createBest()` respect a
user preference: "System engine" or "Built-in engine".

### Smaller items
- Pass `WritingArea` and pre-context to **ML Kit** (not done today). This helps case
  and size disambiguation on Android and iOS.
- Add a dedicated **Japanese** model path instead of routing Japanese through `ch_rec`.
- Run inference with more than one thread when the device has idle cores, for faster
  first-pass OCR on desktop.

## 3. What 2.0 does: reading without a grid

**The wish of the community (Dec 2026):** write anywhere, at any size, and it is read. Today this is only reliable with one character in
each square of a grid, which nobody likes to write in.

**Where the complaints come from** (the maintainer, 2026-12-31): mainly Linux and Android. Debian and Arch Linux; plain Android, several
Samsung One UI versions, and a HarmonyOS 4 that runs only the Android build. Reading works best on Windows, but that engine exists only
there, which is no base to build on. So:

- **The aim is one engine of our own on every system (O5), in 2.0.0.** It is the default wherever it reads better than what the system
  has, on the O1 pages. The engines of the systems stay as a choice.
- It has to work without Google services, without a network and on a slow tablet. Its size in the packages counts, too.
- Which model it uses is decided by O1. Linux already has one through ONNX Runtime (PP-OCRv5 mobile), which is the first candidate.
- **If no model is good enough by then,** O6 still helps every engine, and 2.0.0 says plainly what it can and can't read.

**Decided on 2026-12-31**, after the first tests:

- **Lines are found by a small network of our own** that looks at the strokes, not at a picture (O6). On made-up pages it finds 98 to 100 % of them exactly, also in columns and mixed languages, where every simpler way failed somewhere.
- **PP-OCRv6 small reads on every system.** ML Kit and the mode with one character in each square go.
- **Handwritten math is part of 2.0.0.** It needs a large model, which is an optional download and also reads hard handwriting better. It runs on the processor, through Vulkan, and for those who build SpeedyNote themselves through CUDA and ROCm. Better graphics drivers (Turnip) and the NPU of phones are tried.
- **No more boxes with recognized text on the page.** The ink itself knows its text: it can be searched, selected, copied and corrected, and on request be tidied up or turned into text.

**How "Read thoroughly" works** (January 2027):

- It is PaddleOCR-VL-1.8 with llama.cpp, in a **program of its own** (`source/thorough`), which the app starts when it is needed. If the
  system stops it, the app goes on. While the pen is down it is held. The 900 MB are fetched once, after asking
  (`tools/thorough/README.md`).
- The small engine has always read first. The large one gets pictures of up to six lines of it. Its answer is laid onto **our** lines and
  strokes, so searching, selecting and correcting work as before. A line that looks doubtful is asked again by itself.
- **A large model makes things up when it can't read something.** So both answers are compared, word by word: where the small engine was
  sure and the large one wasn't, the small one's word stays. So does the whole line if the large one left it out, repeated itself, or took
  scribbles for a formula. The limits come from 2,282 lines by other people (`source/ocr/ThoroughText`).
- What a person typed or corrected is never changed.
- A chip is tried once with a small picture, and the fastest one that reads it right is used: Vulkan, Metal or the processor. On phones with a
  Snapdragon also the NPU, or Mesa's driver Turnip for the picture (`tools/thorough/README.md`).

**"Tidy up" and "Make text"** (January 2027), only when somebody asks, for a selection, a page or a notebook, each one step to undo:

- **Tidy up** needs no model and works in any script: it only moves points (`source/ocr/InkTidy`). *Straight*: words stand on their line, lines are
  level. *Even*: also the same size, distance and left edge, or the lines of the paper if it was written on them. *Smooth*: also less
  trembling, with the corners kept. Drawings and shapes stay, formulas move as a whole. It always begins with the ink as it was written.
- **Make text** puts a text box in the place of the ink, with its lines, size and colours (`source/ocr/InkToText`). What wasn't read stays ink.
  So do lines with a formula that nobody has read thoroughly, also within a sentence (x²): the small engine sees the letters, but not how they stand.
- **"Back to my ink"** gives the same strokes, with the same ids. They are in the notebook
  ([format](../FORMAT_V4.md#ink-that-was-made-into-something-else)). What took the large model long isn't read again.
- The letters are those of a handwriting font, or of any other. Two are in every package, and people can add their own (`resources/fonts/README.md`).
- A whole notebook is done page by page with one more in memory, and the step to undo it is in a file of the cache.

**O1, small.** 20 to 30 pages by several people, in Chinese, English and both mixed: neat and fast, small and large, slanted, on
blank, lined and squared paper. Each with its right text and where its lines are. Only from people who agree; what may not be
published stays out of the repository. The maintainer asks in the group and says when there are pages; until then O6 is built and tested with
strokes that are made up or recorded on our own devices. For every engine two numbers: mistakes with **our** lines, and with the lines given **by hand**.
The difference is what O6 can win. What is left is the engine itself (O2 to O4).

**O6, lines and characters from the strokes.**
- The size of the writing comes from groups of strokes that belong together, not from single strokes. For Chinese that is a character.
- Whoever writes goes on where the last stroke was. The order and the time of the strokes say more about lines than their height
  alone, and later corrections are put where they belong.
- A line may be slanted or bent. Two columns, a note at the edge and a drawing are not one line.
- ML Kit gets the height of the line and the text before it ([Google recommends both](https://developers.google.com/ml-kit/vision/digital-ink-recognition/android)).
- On Windows the system finds the lines. Whether ours are better is measured.
- Lines and squares of the paper become a hint, not a condition. The grid mode stays as an option as long as it is better anywhere.
- As everywhere: the work after a stroke depends on what is near it, not on the page or the notebook.

**If the engine is the limit:** on Linux the larger PP-OCRv5 *server* model is the first to try. Its
[model card](https://huggingface.co/PaddlePaddle/PP-OCRv5_server_rec_onnx) says that 58 % of handwritten lines in Chinese and in English are read
without a single mistake, so it isn't perfect either. A commercial engine such as MyScript is closed and paid, which doesn't fit SpeedyNote's licence.

## 4. Sub-phases

| ID | Sub-phase | Size | Exit criteria |
|---|---|---|---|
| O1 | Eval set and benchmark runner | M | Baseline CER for all engines committed |
| O6 | Lines and characters from the strokes (§3). In 2.0.0 | M | Without a grid no more mistakes than with one today; the target after O1 |
| O2 | Preprocessing fixes | S–M | Linux Latin CER improves measurably on O1, with no regression on macOS Vision (they share the rasterizer) |
| O3 | Beam search and lexicon. **Done**, for seven languages and for pairs of Chinese characters | M | Further CER drop on Latin |
| O4 | Model evaluation and selection | M | A decision record. Optional model downloads wired through the existing on-demand downloader. |
| O5 | One engine of our own on every system (§3). In 2.0.0 | L | Linux, Android with and without Google services, Windows and macOS read the O1 pages with it, equally well |

## 5. How well it reads

Measured in January 2027. Wrong characters in percent, without counting capitals, spaces and formulas. Lower is better. "Small" is the
engine in the app, with and without the lists of words; "large" is "Read thoroughly". All of them got the lines that our network finds, except in
the last column, where Apple Vision looked at the whole page by itself.

| Pages | Small, without lists | **Small** | **Large** | Apple Vision, our lines | Apple Vision, alone |
|---|---|---|---|---|---|
| English sentences by 170 people ([BRUSH](https://github.com/brownvc/decoupled-style-descriptors)) | 8.0 | **5.6** | **4.2** | 9.0 | 9.3 |
| Real pages of notes, 8 notebooks ([Xournal++](https://huggingface.co/datasets/PellelNitram/xournalpp_htr_benchmark)) | 12.9 | **8.4** | **7.4** | 15.2 | 63.6 |
| German words by one person ([v2testing, v3testing](https://huggingface.co/finnbusse)) | 7.8 | **2.1** | **1.7** | 3.4 | 28.9 |
| Hasty notes by one person, English | 15.5 | **6.5** | **0.5** | 95.6 | 98.1 |
| The same person, Chinese | 6.0 | **3.3** | **2.2** | 38.8 | 84.7 |
| The same person, both in one line | 16.8 | **9.1** | **2.7** | 83.1 | 81.2 |

Windows Ink on the same hasty notes: Chinese 7.1, both mixed 66.1. It can't be compared in English, because the system of the test tablet has
only the Chinese recognizer. The pages were only used for measuring: nothing was trained with them, and they are in no package. One
person's pages say little about how others fare; pages by more people are still welcome.

**What the aims were:** at most 10 % wrong on public English pages with the small engine: reached. At most 6 % with the large one: reached for
the 170 people, missed on the eight notebooks (7.4). German a third better than before, at most 9 % with the large one: reached. At least as good as Windows Ink
without a grid: reached, as far as it could be compared.

**Marking doubt:** the words that are marked as unsure contain about 86 % of all wrong ones, and 10 % of the right ones are marked as well.

**What it can't read well:**

- Formulas, with the small engine. They need "Read thoroughly", and even then an exponent or an index goes wrong now and then.
- Very hasty or joined writing. On pages that were traced from photos of fast writing, a quarter of the characters is wrong with the small engine.
- Spelling mistakes: "Read thoroughly" sometimes corrects them instead of reading what is there.
- Names, abbreviations and technical words: the lists of words don't know them. What was read clearly stays as it is.
- Languages without a list, such as Polish or Swedish: read as before, without the help.
- Korean, Cyrillic and Greek have to be ticked first, and were only tested with handwriting fonts.
- Arabic, Hebrew, Hindi, Thai and others aren't read at all.
- Writing in a circle, upside down or across a drawing: not tested.
