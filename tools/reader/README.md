# The network that reads handwriting

`resources/ocr/reader.bin` is part of the program. `source/ocr/LineReader` reads lines of handwriting with it, calculated by
ncnn (`thirdparty/ncnn`).

It is **PP-OCRv6 small (recognition)** by PaddlePaddle, [Apache 2.0](https://www.apache.org/licenses/LICENSE-2.0), unchanged
but for its format. 18,709 signs: Latin letters with and without accents, Chinese (simplified and traditional), Japanese,
digits and signs. Not Korean, Cyrillic, Arabic or others: for those there will be models to download.

## Made like this

1. The model as ONNX, from `PaddlePaddle/PP-OCRv6_small_rec_onnx` (`inference.onnx`, sha256 `5435fd747c9e0efe15a96d0b378d5bd157e9492ed8fd80edf08f30d02fa24634`) with its `inference.yml`,
   which has the signs.
2. `pnnx inference.onnx inputshape=[1,3,48,320] inputshape2=[1,3,48,640] fp16=1` gives `inference.ncnn.param` and `.bin`. The weights
   are saved with 16 bits and calculated with 32.
3. `python3 make_model.py inference.yml inference.ncnn.param inference.ncnn.bin ../../resources/ocr/reader.bin`

After a change here or in `source/ocr/LinePicture`, run `speedynote --test-line-reader` and the bench (`--bench-ocr`) on the
same pages as before. Raise `InkText::kGeneration`, or notebooks keep what was read before.

`take_ncnn.sh` takes a newer ncnn.
