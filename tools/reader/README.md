# The network that reads handwriting

`resources/ocr/reader.bin` is part of the program. `source/ocr/LineReader` reads lines of handwriting with it, calculated by
ncnn (`thirdparty/ncnn`).

It is **PP-OCRv6 small (recognition)** by PaddlePaddle, [Apache 2.0](https://www.apache.org/licenses/LICENSE-2.0), unchanged
but for its format. 18,709 signs: Latin letters with and without accents, Chinese (simplified and traditional), Japanese,
digits and signs. Not Korean, Cyrillic, Arabic or others: for some of those there are [further files](#further-scripts).

## Made like this

1. The model as ONNX, from `PaddlePaddle/PP-OCRv6_small_rec_onnx` (`inference.onnx`, sha256 `5435fd747c9e0efe15a96d0b378d5bd157e9492ed8fd80edf08f30d02fa24634`) with its `inference.yml`,
   which has the signs.
2. `pnnx inference.onnx inputshape=[1,3,48,320] inputshape2=[1,3,48,640] fp16=1` gives `inference.ncnn.param` and `.bin`. The weights
   are saved with 16 bits and calculated with 32.
3. `python3 make_model.py inference.yml inference.ncnn.param inference.ncnn.bin ../../resources/ocr/reader.bin`

After a change here or in `source/ocr/LinePicture`, run `speedynote --test-line-reader` and the bench (`--bench-ocr`) on the
same pages as before. Raise `InkText::kGeneration`, or notebooks keep what was read before.

`take_ncnn.sh` takes a newer ncnn.

## Further scripts

Files of the same form that aren't in the program. SpeedyNote fetches one when somebody ticks it in "Languages of the
handwriting". They are **PP-OCRv5 mobile (recognition)** by PaddlePaddle, [Apache 2.0](https://www.apache.org/licenses/LICENSE-2.0),
converted in the same three steps.

| File | Scripts | From `PaddlePaddle/…` (`inference.onnx`, sha256) | Size | sha256 of the file |
|---|---|---|---|---|
| `reader-korean-1.bin` | Korean, Latin | `korean_PP-OCRv5_mobile_rec_onnx`, `92f0b7785e64fc9090106a241cf4c1eb97472824558272751b88a2a4476d3a08` | 6,751,128 | `e5c5356b919087936b8721afcd9cf9681af984cf8400417729ec1d47c23136a3` |
| `reader-cyrillic-1.bin` | Russian, Ukrainian, Bulgarian and others, Latin | `cyrillic_PP-OCRv5_mobile_rec_onnx`, `5371ee1ddaa7983cc62d0818d99e982b6804638c85e4f960d59a574094e172e5` | 4,021,464 | `95c569cbd46391bc5d15614bae09dab8eb6e0f460d9e6f6911d0e268180db925` |
| `reader-greek-1.bin` | Greek, Latin | `el_PP-OCRv5_mobile_rec_onnx`, `2acf17fcaea2bc81b878e311e6263b8885f48bb03796f75f9f30ed3242bbaa6d` | 3,899,768 | `f477211f076f4b5f2b114af5717093cacef79a8d5307f388599d59545d1721f0` |

They are in the release "models" of this repository and at ModelScope. `source/ocr/ReaderFiles.cpp` has the addresses, sizes and
checksums. **A file is never replaced:** a better one is called `…-2.bin`, or older versions of SpeedyNote would no longer
accept what they get. To try files without uploading them, put them on any web server and start SpeedyNote with
`SPEEDYNOTE_MODELS=http://127.0.0.1:8000`, or point `SPEEDYNOTE_MODEL_FOLDER` to a folder that has them.

Each line is first looked at by the further networks. One of them gets it if most of the line is in its script. Only if none
does, the program's own network reads it. That order matters: the program's network doesn't know what it doesn't know, and
reads "Купить" as "Kynumb" without any doubt.
