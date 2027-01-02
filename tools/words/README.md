# The words that help to read handwriting

`resources/ocr/words` is part of the program: the words of seven languages, and how usual each is (`*.words`), and for Chinese, simplified
and traditional, the 200,000 most usual pairs of signs (`zh.pairs`). `source/ocr/LineWords`
chooses with them between what the network takes for possible. "abtiehen" becomes "abziehen", for example, and 鸣蛋 becomes 鸡蛋.

| Language | Words | | Language | Words |
|---|---|---|---|---|
| English (en) | 120,000 | | Portuguese (pt) | 120,000 |
| German (de) | 152,598 | | Italian (it) | 120,000 |
| French (fr) | 120,000 | | Dutch (nl) | 69,523 |
| Spanish (es) | 120,000 | | | |

A line in another language is left as the network reads it. What is in no list, like a name, stays unless the network was in doubt.

## From where

- [FrequencyWords](https://github.com/hermitdave/FrequencyWords) by Hermit Dave, `content/2018/<language>/<language>_full.txt` (Chinese: `zh_cn` as `sub/zh.txt`, and `zh_tw`): words in film
  subtitles of OpenSubtitles. [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/)
- Wikipedia, as texts in [wikimedia/wikipedia](https://huggingface.co/datasets/wikimedia/wikipedia), `20231101.<language>`, one file of each: the one in the
  middle (en 20, de 10, fr 8, es 6, pt 3, it 5, nl 3; of Chinese 1 and 4). By the authors of Wikipedia, [CC BY-SA 3.0](https://creativecommons.org/licenses/by-sa/3.0/)

The lists are a mixture of both, **under CC BY-SA 4.0**. They may be used and changed by anybody who says where they are from and
keeps this licence. It allows their use in a program under the GPL 3.

Not used: wordfreq, as its author doesn't want it in programs that are made with the help of AI.

## Made like this

1. `sub/<language>.txt` and `wiki/<language>.parquet` into a folder
2. `count.py <folder> <language> 0 2` and `… 1 2`
3. `make.py <folder> ../../resources/ocr/words en:120000 de:250000 fr:120000 es:120000 pt:120000 it:120000 nl:120000`
4. `pairs.py <folder> ../../resources/ocr/words/zh.pairs 200000`

A word needs to be in both sources, or often in one of them. That leaves out most misspellings. `make.py` says how the files look.

For another language: make its file, name it in `resources.qrc` and in `source/ocr/LineWords.cpp`, and raise `InkText::kGeneration`. Then run
`speedynote --test-line-reader`, and `--bench-ocr` on the same pages as before.

| File | SHA-256 |
|---|---|
| `en.words` | `3659c8ed2c13b51a494ec41f3d11cf06fcbaf76cf850c8b63c1cea0875ed9168` |
| `de.words` | `0ac2ac8a4494039ba616d23d5cacb7edf08537b6c46ef1a3240a9926967ac918` |
| `fr.words` | `4a85a2b3e928b74d5c9b6a31d9ec5c2c489d1e3d25291736952d3f9601943ab3` |
| `es.words` | `bdaaed9dab54a6f4aa078fad0f1116b7ddce5f467ec1e84ae0e21d605429700b` |
| `pt.words` | `6016e694888161875eaf71c3ec6d4c1bf997d3bf0c2dd30bc4f9ec53b6ae5a27` |
| `it.words` | `088c244d30faa28283e1e58bff8a2e0318def72ec97569c594b96da58d07e76c` |
| `nl.words` | `74f5ff5ec07e32afd070536909541f048b9587ad7994c8df65d52d4b480a9cfe` |
| `zh.pairs` | `a7e5986d0faee673630ab4737d8c80e2fe947ead8e68fc8f20860120eae51e2a` |
